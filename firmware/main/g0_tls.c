// TLS ハンドシェイク 1 回分の計測（ヒープ・時間・ピーク）
//
// 仕様 v0.5.1 §15.1 の「TLS ハンドシェイク時最大消費」を測る。
//
// 前提:
//   - 証明書検証を **有効**にする（CA バンドル + ホスト名 + 日付）。
//     検証を無効にすると handshake の消費が実際より小さく出るため、
//     G0 の目的（必要メモリの実測）に使えない。
//   - したがって SNTP で時刻を合わせてから実行する（main 側で同期）。
//     `t` 押下時に時刻が未同期なら警告を出し、そのまま試行する。

#include "g0.h"

#include <inttypes.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "g0.tls";

static volatile bool s_sampling;
static uint32_t      s_min_free;
static uint32_t      s_min_largest;
static uint32_t      s_samples;

static void sample_task(void *arg)
{
    (void)arg;
    while (s_sampling) {
        const uint32_t f = esp_get_free_heap_size();
        const uint32_t l = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        if (f < s_min_free)    s_min_free    = f;
        if (l < s_min_largest) s_min_largest = l;
        s_samples++;
        vTaskDelay(pdMS_TO_TICKS(CONFIG_G0_SAMPLE_PERIOD_MS));
    }
    vTaskDelete(NULL);
}

void g0_tls_probe_once(void)
{
    const uint32_t free_before    = esp_get_free_heap_size();
    const uint32_t largest_before = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);

    s_min_free    = free_before;
    s_min_largest = largest_before;
    s_samples     = 0;
    s_sampling    = true;

    if (xTaskCreate(sample_task, "g0_tls_sample", 2048, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "sampler task create failed");
        s_sampling = false;
        return;
    }

    const esp_http_client_config_t cfg = {
        .url                   = "https://" CONFIG_G0_TLS_HOST CONFIG_G0_TLS_PATH,
        .crt_bundle_attach     = esp_crt_bundle_attach,   // SEC-07: CA 検証を有効にする
        .timeout_ms            = 15000,
        .disable_auto_redirect = true,
        .buffer_size           = 1024,
        .buffer_size_tx        = 1024,
    };

    const int64_t t0 = esp_timer_get_time();
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    esp_err_t err = ESP_FAIL;
    int status = -1;

    if (cli == NULL) {
        err = ESP_ERR_NO_MEM;
    } else {
        esp_http_client_set_method(cli, HTTP_METHOD_GET);
        err = esp_http_client_perform(cli);
        if (err == ESP_OK) {
            status = esp_http_client_get_status_code(cli);
        }
        esp_http_client_cleanup(cli);
    }

    const int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000;
    s_sampling = false;
    vTaskDelay(pdMS_TO_TICKS(CONFIG_G0_SAMPLE_PERIOD_MS * 2));

    const uint32_t free_after = esp_get_free_heap_size();

    printf("# TLS host=%s err=%s http=%d elapsed_ms=%" PRId64
           " free_before=%" PRIu32 " free_after=%" PRIu32
           " peak_used=%" PRIu32 " min_free=%" PRIu32
           " min_largest=%" PRIu32 " delta=%" PRId32 " samples=%" PRIu32 "\n",
           CONFIG_G0_TLS_HOST, esp_err_to_name(err), status, elapsed_ms,
           free_before, free_after,
           (free_before > s_min_free) ? (free_before - s_min_free) : 0u,
           s_min_free, s_min_largest,
           (int32_t)free_after - (int32_t)free_before,
           s_samples);
}
