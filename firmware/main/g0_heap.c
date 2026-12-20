// ヒープの最小値追跡（G0 の主目的のひとつ）
//
// 仕様 v0.5.1 §10.1 / §15.1 では、以下を実測することが要求される。
//  - TLS 送信時を含む最小空きヒープ
//  - 最大連続空き領域
//  - タスクスタック余裕
//  - キューあふれ
//
// ここでは esp_timer の周期コールバックでサンプリングする。
// 周期を短くしすぎると、そのこと自体がヒープを消費するため 5ms 既定とした。

#include "g0.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "g0.heap";

static esp_timer_handle_t s_timer;
static g0_heap_min_t      s_min;
static bool               s_running;

static void sample(void *arg)
{
    (void)arg;
    const uint32_t free_now = esp_get_free_heap_size();
    const uint32_t largest  = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);

    if (free_now < s_min.free_min)       s_min.free_min    = free_now;
    if (largest  < s_min.largest_min)    s_min.largest_min = largest;
    s_min.samples++;
}

void heap_min_reset(void)
{
    memset(&s_min, 0, sizeof(s_min));
    s_min.free_min    = UINT32_MAX;
    s_min.largest_min = UINT32_MAX;
}

void heap_min_start(uint32_t period_ms)
{
    if (s_running) {
        // 連続して押された場合は、最小値の追跡を継続する（リセットしない）。
        ESP_LOGI(TAG, "heap sampling already running");
        return;
    }

    const esp_timer_create_args_t args = {
        .callback = sample,
        .name     = "g0_heap",
    };
    if (s_timer == NULL) {
        ESP_ERROR_CHECK(esp_timer_create(&args, &s_timer));
    }
    ESP_ERROR_CHECK(esp_timer_start_periodic(s_timer, (uint64_t)period_ms * 1000));
    s_running = true;
    ESP_LOGI(TAG, "heap sampling started (%u ms)", (unsigned)period_ms);
}

void heap_min_stop(g0_heap_min_t *out)
{
    if (!s_running) {
        if (out) { *out = s_min; }
        return;
    }
    esp_timer_stop(s_timer);
    s_running = false;
    if (out) { *out = s_min; }
    ESP_LOGI(TAG, "heap sampling stopped after %u samples",
             (unsigned)s_min.samples);
}

bool heap_min_running(void)
{
    return s_running;
}
