// 1 秒ごとのレポート出力（CSV）
//
// 出力は 1 行 1 秒。G0 の記録（仕様 §15.1）にそのまま貼れる形にする。
// "# " で始まる行はイベント・スナップショット。
//
// 列: uptime_s, rx_total, rx_valid, rx_invalid, other_ap, q_drop, len_avg, rssi_avg,
//     max_gap_ms, free_heap, min_free, largest_block, min_largest,
//     boot_presses, boot_max_ms
//
// 設計メモ:
//  - 1 秒集計はレポート出力の有無にかかわらず毎秒消費する。
//    （出力を止めた期間のカウンタが次回出力へ混ざらないようにするため）

#include "g0.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "g0.report";

static volatile bool s_enabled;
static uint32_t      s_min_free    = UINT32_MAX;
static uint32_t      s_min_largest = UINT32_MAX;

void report_set_enabled(bool en) { s_enabled = en; }
bool report_enabled(void)        { return s_enabled; }

static void report_task(void *arg)
{
    (void)arg;

    printf("# uptime_s,rx_total,rx_valid,rx_invalid,other_ap,q_drop,len_avg,rssi_avg,"
           "max_gap_ms,free_heap,min_free,largest_block,min_largest,"
           "boot_presses,boot_max_ms\n");

    const int64_t t_start = esp_timer_get_time();
    int64_t next = t_start + 1000000;

    for (;;) {
        const int64_t now = esp_timer_get_time();
        const int64_t wait_us = next - now;
        if (wait_us > 0) {
            vTaskDelay(pdMS_TO_TICKS((uint32_t)(wait_us / 1000) + 1));
        }
        if (esp_timer_get_time() < next) {
            continue;   // tick 粒度の丸めで早く起きた場合は待ち直す
        }
        next += 1000000;

        const uint32_t free_now    = esp_get_free_heap_size();
        const uint32_t largest_now = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        if (free_now < s_min_free)       s_min_free    = free_now;
        if (largest_now < s_min_largest) s_min_largest = largest_now;

        // 集計は常に消費する
        g0_csi_second_t sec;
        csi_probe_consume(&sec);

        if (!s_enabled) {
            continue;
        }

        const uint32_t len_avg  = sec.valid ? (sec.len_sum / sec.valid) : 0;
        const int32_t  rssi_avg = sec.valid ? (sec.rssi_sum / (int32_t)sec.valid) : 0;
        const uint32_t uptime_s = (uint32_t)((esp_timer_get_time() - t_start) / 1000000);

        printf("%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32
               ",%" PRIu32 ",%" PRIu32 ",%" PRId32 ",%" PRIu32
               ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32
               ",%" PRIu32 ",%" PRIu32 "\n",
               uptime_s,
               sec.total, sec.valid, sec.invalid, sec.other_ap, sec.queue_drop,
               len_avg, rssi_avg, sec.max_gap_ms,
               free_now, s_min_free, largest_now, s_min_largest,
               boot_probe_press_count(),
               boot_probe_max_press_ms());
    }
}

esp_err_t report_start(void)
{
    if (xTaskCreate(report_task, "g0_report", 4096, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_ERR_NO_MEM;
    }
    s_enabled = true;
    ESP_LOGI(TAG, "report started (1 line / s)");
    return ESP_OK;
}
