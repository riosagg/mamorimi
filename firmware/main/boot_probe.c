// BOOT ボタンの押下時間計測（仕様 v0.5.1 §6.5 / §15.1）
//
// 方針:
//  - 押下開始から離すまでを計り、離した瞬間に 1 回だけ分類する。
//  - しきい値に達した瞬間には何も発火しない（多重発火の防止）。
//  - 計測結果に加え、初回セットアップ AP の再公開用に 5～15 秒の押下を数える。
//
// 注意:
//  - BOOT は ESP32-C3 で GPIO9、ESP32-S3 で GPIO0。
//    起動時に押しているとブートローダへ入るため、
//    電源投入時の押下時間を別途記録し、通常起動できたかを確認できるようにする。

#include "g0.h"

#include <stdatomic.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "g0.boot";

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define BOOT_GPIO GPIO_NUM_0
#else
#define BOOT_GPIO GPIO_NUM_9
#endif

static volatile uint32_t s_press_count;
static volatile uint32_t s_max_press_ms;
static uint32_t s_boot_pressed_ms;
static atomic_uint s_setup_requests;
static bool     s_started;

uint32_t boot_probe_press_count(void)        { return s_press_count; }
uint32_t boot_probe_max_press_ms(void)       { return s_max_press_ms; }
uint32_t boot_probe_boot_time_pressed_ms(void) { return s_boot_pressed_ms; }
uint32_t boot_probe_setup_requests(void)      { return atomic_load(&s_setup_requests); }

static g0_boot_class_t classify(uint32_t ms)
{
    if (ms >= 15000) {
        return G0_BOOT_FACTORY_STAGE1;
    }
    if (ms >= 5000) {
        return G0_BOOT_AP_WINDOW;
    }
    if (ms >= 1000) {
        return G0_BOOT_SHORT;
    }
    return G0_BOOT_NONE;
}

static const char *class_name(g0_boot_class_t c)
{
    switch (c) {
    case G0_BOOT_SHORT:          return "SHORT";
    case G0_BOOT_AP_WINDOW:      return "AP_WINDOW(5-15s)";
    case G0_BOOT_FACTORY_STAGE1: return "FACTORY_STAGE1(>=15s)";
    case G0_BOOT_NONE:
    default:                     return "NONE";
    }
}

static void boot_task(void *arg)
{
    (void)arg;

    // 押下中=0、離している=1 になるよう内部プルアップを有効にする。
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOOT_GPIO,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    int prev = gpio_get_level(BOOT_GPIO);
    int64_t press_start = 0;

    if (prev == 0) {
        // 起動時に押されていた時間を測る（G0 のブートモード競合確認用）
        const int64_t t0 = esp_timer_get_time();
        while (gpio_get_level(BOOT_GPIO) == 0) {
            vTaskDelay(1);
        }
        s_boot_pressed_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
        ESP_LOGW(TAG, "BOOT was held at startup for %u ms", (unsigned)s_boot_pressed_ms);
        prev = 1;
    }

    for (;;) {
        const int cur = gpio_get_level(BOOT_GPIO);
        if (prev == 1 && cur == 0) {
            press_start = esp_timer_get_time();
        } else if (prev == 0 && cur == 1) {
            const uint32_t ms = (uint32_t)((esp_timer_get_time() - press_start) / 1000);
            const g0_boot_class_t c = classify(ms);
            s_press_count++;
            if (ms > s_max_press_ms) {
                s_max_press_ms = ms;
            }
            if (c == G0_BOOT_AP_WINDOW) {
                atomic_fetch_add(&s_setup_requests, 1);
            }
            ESP_LOGI(TAG, "BOOT released: %u ms -> %s", (unsigned)ms, class_name(c));
        }
        prev = cur;
        // 既定の 100 Hz では 10 ms ごとに確認し、待機中は他のタスクに実行時間を渡す。
        vTaskDelay(1);
    }
}

esp_err_t boot_probe_start(void)
{
    if (s_started) {
        return ESP_OK;
    }
    if (xTaskCreate(boot_task, "g0_boot", 3072, NULL, 3, NULL) != pdPASS) {
        ESP_LOGE(TAG, "task create failed");
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    return ESP_OK;
}
