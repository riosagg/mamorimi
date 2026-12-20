// G0 エントリポイント
//
// 目的（仕様 v0.5.1 §15.1 / G0）:
//   1. 実ルーターから 30 分以上 CSI を取得し、有効レートを測る
//   2. 25 / 50 / 100 件/s を比較する
//   3. ヒープ・最大連続空き・タスク余裕を測る
//   4. BOOT(5s/15s) を実機で区別できるか確認する
//
// 起動の流れ:
//    NVS → Wi-Fi 設定の復元または G2 初回設定 → STA 接続 → 計測タスク開始
//
// 出力は CSV 1 行/秒。PC 側でそのまま保存できる。

#include "g0.h"
#include "g0_traffic.h"
#include "g2_wifi_setup.h"

#include <inttypes.h>
#include <stdio.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#if __has_include("esp_check.h")
#include "esp_check.h"
#else
#define ESP_RETURN_ON_ERROR(x, tag, msg) do { esp_err_t __e = (x); if (__e != ESP_OK) { ESP_LOGE(tag, "%s: %s", msg, esp_err_to_name(__e)); return __e; } } while (0)
#endif

static const char *TAG = "g0.main";

#define WIFI_CONNECT_TIMEOUT_MS (30000)

static volatile bool s_got_ip;
static int64_t       s_connect_start;

#ifdef CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE
static esp_err_t init_system_nvs(void)
{
#ifdef CONFIG_NVS_ENCRYPTION
    // 既定の領域にも既存の鍵だけを使う。起動時の鍵生成は行わない。
    nvs_sec_cfg_t keys = {0};
    esp_err_t err = nvs_flash_read_security_cfg_v2(nvs_flash_get_default_security_scheme(), &keys);
    if (err == ESP_OK) {
        err = nvs_flash_secure_init(&keys);
    }
    mbedtls_platform_zeroize(&keys, sizeof(keys));
    return err;
#else
    // PHY の校正値を保存する既定領域。Wi-Fi の資格情報は専用領域に保存する。
    return nvs_flash_init_partition("nvs");
#endif
}
#endif

// TLS の証明書検証には正しい時刻が要る（仕様 §5.1）。
// G0 では SNTP を 1 回だけ試し、失敗しても測定は継続する。
static void start_sntp(void)
{
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sntp init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "SNTP started; waiting up to 10 s");
    err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000));
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "time synchronized");
    } else {
        ESP_LOGW(TAG, "time NOT synchronized (%s); TLS date check will fail",
                 esp_err_to_name(err));
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base,
                              int32_t id, void *data)
{
    (void)arg;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *e = data;
        csi_probe_set_bssid(e ? e->bssid : NULL);
        if (e != NULL) {
            ESP_LOGI(TAG, "target bssid %02x:%02x:%02x:%02x:%02x:%02x ch=%u",
                     e->bssid[0], e->bssid[1], e->bssid[2],
                     e->bssid[3], e->bssid[4], e->bssid[5], e->channel);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        csi_probe_set_bssid(NULL);
        s_got_ip = false;
        const wifi_event_sta_disconnected_t *d = (const wifi_event_sta_disconnected_t *)data;
        ESP_LOGW(TAG, "STA disconnected (reason=%d), retrying", d ? d->reason : -1);
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_STOP) {
        csi_probe_set_bssid(NULL);
        s_got_ip = false;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "got ip " IPSTR " in %" PRId64 " ms",
                 IP2STR(&e->ip_info.ip),
                 (esp_timer_get_time() - s_connect_start) / 1000);
        s_got_ip = true;
    }
}

static esp_err_t wifi_get_config(esp_netif_t *sta_netif, wifi_config_t *sta)
{
    esp_err_t stored = g0_wifi_store_load(sta);
    if (stored == ESP_ERR_NVS_NOT_FOUND) {
        for (;;) {
            const esp_err_t setup = g2_wifi_setup_run(sta_netif);
            if (setup == ESP_OK) {
                stored = g0_wifi_store_load(sta);
                ESP_RETURN_ON_ERROR(stored, TAG, "load Wi-Fi settings after setup");
                break;
            }
            if (setup != ESP_ERR_TIMEOUT) {
                return setup;
            }
            const uint32_t seen = boot_probe_setup_requests();
            ESP_LOGI(TAG, "Setup AP closed. Hold BOOT for 5 to 15 seconds and release to reopen.");
            while (boot_probe_setup_requests() == seen) {
                vTaskDelay(pdMS_TO_TICKS(200));
            }
        }
    }
    if (stored == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi settings restored from encrypted NVS");
    } else {
        // 暗号化領域を利用できない検証用基板でも RAM のみで計測できる。
        if (g0_wifi_store_ready()) {
            ESP_LOGW(TAG, "Wi-Fi settings read failed (%s). Enter settings for this boot.",
                     esp_err_to_name(stored));
        }
        g0_console_read_wifi_config(sta);
    }
    return ESP_OK;
}

static esp_err_t wifi_start(void)
{
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif_init");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event_loop");

    esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    init_cfg.nvs_enable = false;
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_cfg), TAG, "wifi_init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "set_storage");

    wifi_config_t sta = {0};
    esp_err_t err = wifi_get_config(sta_netif, &sta);
    if (err == ESP_OK) {
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (err == ESP_OK) {
        sta.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        sta.sta.pmf_cfg.capable = true;
        err = esp_wifi_set_config(WIFI_IF_STA, &sta);
    }
    mbedtls_platform_zeroize(&sta, sizeof(sta));
    ESP_RETURN_ON_ERROR(err, TAG, "configure Wi-Fi station");

    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                  wifi_event_handler, NULL),
                        TAG, "handler wifi");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                  wifi_event_handler, NULL),
                        TAG, "handler ip");

    // 省電力は G0 では無効。CSI レートへの影響を測る前に、変数を減らす。
    ESP_RETURN_ON_ERROR(esp_wifi_set_ps(WIFI_PS_NONE), TAG, "set_ps");
    ESP_RETURN_ON_ERROR(esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20), TAG, "bw");

    s_connect_start = esp_timer_get_time();
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "wifi_start");
    return ESP_OK;
}

void app_main(void)
{
    printf("\n==== mamorimi G0 firmware ====\n");
    printf("target=%s idf=%s build=%s %s\n",
           CONFIG_IDF_TARGET, esp_get_idf_version(), __DATE__, __TIME__);

#ifdef CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE
    const esp_err_t nvs_err = init_system_nvs();
    if (nvs_err != ESP_OK) {
        ESP_LOGW(TAG, "System NVS unavailable (%s). RF calibration may be repeated.",
                 esp_err_to_name(nvs_err));
    }
#endif

    heap_min_start(CONFIG_G0_SAMPLE_PERIOD_MS);

    // BOOT 計測は最優先で開始（電源投入時の押下を逃さない）
    ESP_ERROR_CHECK(boot_probe_start());

    const esp_err_t store_err = g0_wifi_store_init();
    if (store_err != ESP_OK) {
        ESP_LOGW(TAG, "Encrypted Wi-Fi storage unavailable (%s). Check protected HMAC_UP key in BLOCK_KEY%d. Using RAM.",
                 esp_err_to_name(store_err), CONFIG_G0_WIFI_NVS_HMAC_KEY_ID);
    }
    ESP_ERROR_CHECK(wifi_start());

    // 接続待ち。IP が取れなくても CSI は観測できるため、失敗しても継続する。
    const int64_t deadline = esp_timer_get_time() + (int64_t)WIFI_CONNECT_TIMEOUT_MS * 1000;
    while (!s_got_ip && esp_timer_get_time() < deadline) {
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    if (!s_got_ip) {
        ESP_LOGE(TAG, "STA connect timeout; continuing without traffic target");
    } else {
        start_sntp();
    }

    ESP_ERROR_CHECK(csi_probe_start());
    ESP_ERROR_CHECK(report_start());

    if (s_got_ip) {
        ESP_ERROR_CHECK(traffic_start());
    }

    xTaskCreate(g0_console_task, "g0_cmd", 4096, NULL, 3, NULL);

    ESP_LOGI(TAG, "G0 ready. Run 30 min and capture the CSV. Then press 'i' for summary.");
}
