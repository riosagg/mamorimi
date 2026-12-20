#include "g0.h"

#include <ctype.h>
#include <string.h>

#include "g2_identity.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_sec_provider.h"
#include "sdkconfig.h"

static const char *const PARTITION = "wifi_cfg";
static const char *const NAMESPACE = "station";
static const char *const RECORD_KEY = "config_v1";

typedef struct {
    uint8_t ssid[32];
    uint8_t password[64];
} wifi_record_t;

_Static_assert(sizeof(((wifi_sta_config_t *)0)->ssid) == sizeof(((wifi_record_t *)0)->ssid),
               "Stored SSID size must match wifi_sta_config_t");
_Static_assert(sizeof(((wifi_sta_config_t *)0)->password) == sizeof(((wifi_record_t *)0)->password),
               "Stored password size must match wifi_sta_config_t");

static bool s_ready;
static hmac_key_id_t s_slot = HMAC_KEY_MAX;

esp_err_t g0_wifi_store_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }
    hmac_key_id_t slot;
    esp_err_t err = g2_key_slot(CONFIG_G0_WIFI_NVS_HMAC_KEY_ID, &slot);
    if (err != ESP_OK) {
        return err == ESP_ERR_NOT_FOUND ? ESP_ERR_NVS_SEC_HMAC_KEY_NOT_FOUND : err;
    }

    const nvs_sec_config_hmac_t hmac = { .hmac_key_id = slot };
    nvs_sec_scheme_t *scheme = NULL;
    // 登録 API は既定のスキームも差し替えるため、独自領域の鍵読み出し後に復元する。
    nvs_sec_scheme_t default_scheme = *nvs_flash_get_default_security_scheme();
    err = nvs_sec_provider_register_hmac(&hmac, &scheme);
    if (err != ESP_OK) {
        return err;
    }

    nvs_sec_cfg_t keys = {0};
    err = nvs_flash_read_security_cfg_v2(scheme, &keys);
    nvs_flash_register_security_scheme(&default_scheme);
    nvs_sec_provider_deregister(scheme);
    if (err == ESP_OK) {
        err = nvs_flash_secure_init_partition(PARTITION, &keys);
    }
    mbedtls_platform_zeroize(&keys, sizeof(keys));

    s_ready = err == ESP_OK;
    if (s_ready) {
        s_slot = slot;
    }
    return err;
}

bool g0_wifi_store_ready(void)
{
    return s_ready;
}

hmac_key_id_t g0_wifi_store_key_slot(void)
{
    return s_slot;
}

bool g0_wifi_password_valid(const uint8_t *password, size_t length)
{
    if (length != 64) {
        return length >= 8 && length <= 63;
    }
    for (size_t i = 0; i < length; ++i) {
        if (!isxdigit(password[i])) {
            return false;
        }
    }
    return true;
}

static size_t field_length(const uint8_t *field, size_t capacity)
{
    size_t length = 0;
    while (length < capacity && field[length] != 0) {
        if (field[length] < ' ' || field[length] == 0x7f) {
            return 0;
        }
        ++length;
    }
    for (size_t i = length; i < capacity; ++i) {
        if (field[i] != 0) {
            return 0;
        }
    }
    return length;
}

static bool valid_record(const wifi_record_t *record)
{
    return field_length(record->ssid, sizeof(record->ssid)) != 0 &&
           g0_wifi_password_valid(record->password,
                                  field_length(record->password, sizeof(record->password)));
}

esp_err_t g0_wifi_store_load(wifi_config_t *config)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(PARTITION, NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return err;
    }

    wifi_record_t record = {0};
    size_t length = sizeof(record);
    err = nvs_get_blob(handle, RECORD_KEY, &record, &length);
    nvs_close(handle);
    if (err == ESP_OK) {
        if (length == sizeof(record) && valid_record(&record)) {
            memcpy(config->sta.ssid, record.ssid, sizeof(record.ssid));
            memcpy(config->sta.password, record.password, sizeof(record.password));
        } else {
            err = ESP_ERR_INVALID_STATE;
        }
    }
    mbedtls_platform_zeroize(&record, sizeof(record));
    return err;
}

esp_err_t g0_wifi_store_save(const wifi_config_t *config)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    wifi_record_t record;
    memcpy(record.ssid, config->sta.ssid, sizeof(record.ssid));
    memcpy(record.password, config->sta.password, sizeof(record.password));
    esp_err_t err = ESP_ERR_INVALID_ARG;
    if (valid_record(&record)) {
        nvs_handle_t handle;
        err = nvs_open_from_partition(PARTITION, NAMESPACE, NVS_READWRITE, &handle);
        if (err == ESP_OK) {
            // SSID とパスワードを一つの値として更新する。
            err = nvs_set_blob(handle, RECORD_KEY, &record, sizeof(record));
            if (err == ESP_OK) {
                err = nvs_commit(handle);
            }
            nvs_close(handle);
        }
    }
    mbedtls_platform_zeroize(&record, sizeof(record));
    return err;
}
