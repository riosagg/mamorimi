#include "g2_wifi_setup.h"

#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "g0.h"
#include "g2_identity.h"
#include "g2_setup_http.h"
#include "mbedtls/platform_util.h"

#define CONNECT_TIMEOUT_S 20U
#define RESULT_DISPLAY_S 45U
#define STA_STARTED_BIT BIT0
#define STA_GOT_IP_BIT BIT1
#define STA_FAILED_BIT BIT2

static const char *TAG = "g2.wifi";

static esp_err_t configure_ap(g2_setup_t *setup)
{
    static const char base32[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    uint8_t material[G2_IDENTITY_SIZE];
    wifi_config_t config = {
        .ap = {
            .ssid = "Mimamori-",
            .ssid_len = sizeof("Mimamori-") - 1 + 12,
            .channel = 1,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .pairwise_cipher = WIFI_CIPHER_TYPE_CCMP,
            .max_connection = 1,
        },
    };
    esp_err_t err = g2_identity_read(g0_wifi_store_key_slot(), material);
    if (err == ESP_OK) {
        g2_encode_hex(material, 16, (char *)config.ap.password);
        g2_encode_hex(material + 16, 6, (char *)config.ap.ssid + sizeof("Mimamori-") - 1);
        uint32_t bits = 0;
        unsigned remaining_bits = 0;
        size_t used = 0;
        for (size_t i = 0; i < G2_ADMIN_MATERIAL_SIZE; ++i) {
            bits = (bits << 8) | material[G2_AP_MATERIAL_SIZE + i];
            remaining_bits += 8;
            while (remaining_bits >= 5) {
                remaining_bits -= 5;
                setup->admin_code[used++] = base32[(bits >> remaining_bits) & 31];
            }
        }
        err = esp_wifi_set_config(WIFI_IF_AP, &config);
    }
    mbedtls_platform_zeroize(material, sizeof(material));
    mbedtls_platform_zeroize(&config, sizeof(config));
    return err;
}

typedef struct {
    esp_netif_t *netif;
    EventGroupHandle_t events;
} wifi_trial_t;

static void trial_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    wifi_trial_t *trial = arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(trial->events, STA_STARTED_BIT);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupSetBits(trial->events, STA_FAILED_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        if (event->esp_netif == trial->netif && event->ip_info.ip.addr != 0) {
            xEventGroupSetBits(trial->events, STA_GOT_IP_BIT);
        }
    }
}

static TickType_t ticks_until(int64_t deadline)
{
    const int64_t remaining_us = deadline - esp_timer_get_time();
    return remaining_us > 0 ? pdMS_TO_TICKS(remaining_us / 1000) : 0;
}

static esp_err_t connect_candidate(wifi_trial_t *trial, wifi_config_t *config, uint32_t timeout_s)
{
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_s * 1000000;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) {
        return err;
    }
    const EventBits_t started = xEventGroupWaitBits(trial->events, STA_STARTED_BIT, pdFALSE, pdTRUE,
                                                   ticks_until(deadline));
    if (!(started & STA_STARTED_BIT) || ticks_until(deadline) == 0) {
        return ESP_ERR_TIMEOUT;
    }
    xEventGroupClearBits(trial->events, STA_GOT_IP_BIT | STA_FAILED_BIT);
    config->sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    config->sta.pmf_cfg.capable = true;
    err = esp_wifi_set_config(WIFI_IF_STA, config);
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    if (err != ESP_OK) {
        return err;
    }
    const EventBits_t bits = xEventGroupWaitBits(trial->events, STA_GOT_IP_BIT | STA_FAILED_BIT,
                                                pdFALSE, pdFALSE, ticks_until(deadline));
    if (bits & STA_FAILED_BIT) {
        return ESP_FAIL;
    }
    if (!(bits & STA_GOT_IP_BIT)) {
        return ESP_ERR_TIMEOUT;
    }
    wifi_ap_record_t ap;
    err = esp_wifi_sta_get_ap_info(&ap);
    if (err == ESP_OK &&
        strncmp((const char *)ap.ssid, (const char *)config->sta.ssid, sizeof(config->sta.ssid)) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return err;
}

static esp_err_t test_candidate(esp_netif_t *sta_netif, wifi_config_t *config, uint32_t timeout_s)
{
    wifi_trial_t trial = { .netif = sta_netif, .events = xEventGroupCreate() };
    if (trial.events == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_event_handler_instance_t wifi_handler;
    esp_event_handler_instance_t ip_handler;
    esp_err_t err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, trial_event,
                                                        &trial, &wifi_handler);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, trial_event,
                                                  &trial, &ip_handler);
        if (err == ESP_OK) {
            err = connect_candidate(&trial, config, timeout_s);
            ESP_ERROR_CHECK(esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                                  ip_handler));
        }
        ESP_ERROR_CHECK(esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler));
    }
    vEventGroupDelete(trial.events);
    return err;
}

static esp_err_t serve_setup(httpd_handle_t *server, g2_setup_t *setup, esp_netif_t *sta_netif)
{
    esp_err_t err = g2_setup_http_start(server, setup);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Wi-Fi setup available on device AP at " G2_SETUP_ORIGIN "/");
    }
    uint32_t saved_at = 0;
    while (err == ESP_OK && g2_setup_remaining(setup, g2_setup_now()) != 0) {
        if (setup->result == G2_SETUP_SAVED && g2_setup_now() - saved_at >= RESULT_DISPLAY_S) {
            break;
        }
        if (!atomic_load(&setup->submitted)) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        // 家庭 LAN に STA で参加する間は HTTP を止め、管理 API の入口をなくす。
        ESP_ERROR_CHECK(httpd_stop(*server));
        *server = NULL;
        const uint32_t remaining = g2_setup_remaining(setup, g2_setup_now());
        if (remaining == 0) {
            break;
        }
        const uint32_t timeout = remaining < CONNECT_TIMEOUT_S ? remaining : CONNECT_TIMEOUT_S;
        const esp_err_t tested = test_candidate(sta_netif, &setup->candidate, timeout);
        err = esp_wifi_set_mode(WIFI_MODE_AP);
        if (err != ESP_OK) {
            break;
        }
        if (tested != ESP_OK) {
            setup->result = G2_SETUP_CONNECT_FAILED;
            ESP_LOGI(TAG, "Wi-Fi connection test failed (%s)", esp_err_to_name(tested));
        } else {
            const esp_err_t saved = g0_wifi_store_save(&setup->candidate);
            setup->result = saved == ESP_OK ? G2_SETUP_SAVED : G2_SETUP_SAVE_FAILED;
            if (saved == ESP_OK) {
                saved_at = g2_setup_now();
                ESP_LOGI(TAG, "Wi-Fi settings saved to encrypted NVS");
            } else {
                ESP_LOGW(TAG, "Wi-Fi settings save failed (%s)", esp_err_to_name(saved));
            }
        }
        mbedtls_platform_zeroize(&setup->candidate, sizeof(setup->candidate));
        atomic_store(&setup->submitted, false);
        if (g2_setup_remaining(setup, g2_setup_now()) != 0) {
            err = g2_setup_http_start(server, setup);
        }
    }
    if (setup->result == G2_SETUP_SAVED) {
        return ESP_OK;
    }
    return err == ESP_OK ? ESP_ERR_TIMEOUT : err;
}

esp_err_t g2_wifi_setup_run(esp_netif_t *sta_netif)
{
    if (!g0_wifi_store_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    g2_setup_t *setup = calloc(1, sizeof(*setup));
    if (setup == NULL) {
        return ESP_ERR_NO_MEM;
    }
    atomic_init(&setup->submitted, false);
    atomic_init(&setup->last_action, 0);
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err == ESP_OK) {
        err = configure_ap(setup);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err == ESP_OK) {
        setup->opened_at = g2_setup_now();
        atomic_store(&setup->last_action, setup->opened_at);
        httpd_handle_t server = NULL;
        err = serve_setup(&server, setup, sta_netif);
        ESP_ERROR_CHECK(esp_wifi_stop());
        if (server != NULL) {
            ESP_ERROR_CHECK(httpd_stop(server));
        }
    }
    esp_netif_destroy_default_wifi(ap_netif);
    mbedtls_platform_zeroize(setup, sizeof(*setup));
    free(setup);
    return err;
}
