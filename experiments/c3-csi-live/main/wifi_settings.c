/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "wifi_settings.h"
#include <string.h>
#include <ctype.h>
#include "mbedtls/platform_util.h"

typedef struct { uint32_t version; char ssid[33], password[65]; } wifi_record_t;
static const char home_key[] = "wifi_cfg1";
static const char direct_key[] = "wifi_direct1";

bool wifi_credentials_valid(const wifi_credentials_t *value)
{
    size_t ssid = strnlen(value->ssid, sizeof(value->ssid));
    size_t password = strnlen(value->password, sizeof(value->password));
    if (!ssid || ssid > 32 || password < 8 || password > 64) return false;
    if (password == 64)
        for (unsigned i = 0; i < 64; ++i)
            if (!isxdigit((unsigned char)value->password[i])) return false;
    return true;
}

esp_err_t wifi_credentials_config(const wifi_credentials_t *value, wifi_config_t *config)
{
    if (!wifi_credentials_valid(value)) return ESP_ERR_INVALID_ARG;
    memset(config, 0, sizeof(*config));
    memcpy(config->sta.ssid, value->ssid, strlen(value->ssid));
    memcpy(config->sta.password, value->password, strlen(value->password));
    config->sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    config->sta.pmf_cfg.capable = true;
    return ESP_OK;
}

bool wifi_credentials_from_config(const wifi_config_t *config, wifi_credentials_t *value)
{
    memset(value, 0, sizeof(*value));
    memcpy(value->ssid, config->sta.ssid, sizeof(config->sta.ssid));
    memcpy(value->password, config->sta.password, sizeof(config->sta.password));
    return wifi_credentials_valid(value);
}

static bool record_credentials(const wifi_record_t *record, wifi_credentials_t *value)
{
    memcpy(value->ssid, record->ssid, sizeof(value->ssid));
    memcpy(value->password, record->password, sizeof(value->password));
    return wifi_credentials_valid(value);
}

static esp_err_t save_record(nvs_handle_t store, const char *key, const wifi_record_t *next)
{
    wifi_record_t previous = {0}, verified = {0};
    size_t size = sizeof(previous);
    esp_err_t old = nvs_get_blob(store, key, &previous, &size);
    if (old == ESP_ERR_INVALID_SIZE || (old == ESP_OK && size != sizeof(previous))) {
        old = ESP_ERR_NVS_NOT_FOUND;
    } else if (old != ESP_OK && old != ESP_ERR_NVS_NOT_FOUND) {
        mbedtls_platform_zeroize(&previous, sizeof(previous));
        return old;
    }
    esp_err_t result = ESP_OK;
    if (next ? old != ESP_OK || memcmp(&previous, next, sizeof(*next)) : old == ESP_OK) {
        result = next ? nvs_set_blob(store, key, next, sizeof(*next)) : nvs_erase_key(store, key);
        if (result == ESP_OK) result = nvs_commit(store);
        if (result == ESP_OK) {
            size = sizeof(verified);
            result = nvs_get_blob(store, key, &verified, &size);
            if (!next)
                result = result == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : ESP_ERR_INVALID_STATE;
            else if (result == ESP_OK && (size != sizeof(*next) || memcmp(&verified, next, sizeof(*next))))
                result = ESP_ERR_INVALID_STATE;
        }
        if (result != ESP_OK) {
            // Do not leave an uncommitted candidate for a later settings commit.
            esp_err_t rollback = old == ESP_OK
                ? nvs_set_blob(store, key, &previous, sizeof(previous))
                : nvs_erase_key(store, key);
            if (rollback == ESP_OK) nvs_commit(store);
        }
    }
    mbedtls_platform_zeroize(&previous, sizeof(previous));
    mbedtls_platform_zeroize(&verified, sizeof(verified));
    return result;
}

static esp_err_t save_credentials(nvs_handle_t store, const char *key, uint32_t version,
                                  const wifi_credentials_t *value)
{
    if (value && !wifi_credentials_valid(value)) return ESP_ERR_INVALID_ARG;
    wifi_record_t record;
    memset(&record, 0, sizeof(record));
    record.version = version;
    if (value) {
        memcpy(record.ssid, value->ssid, strlen(value->ssid));
        memcpy(record.password, value->password, strlen(value->password));
    }
    esp_err_t result = save_record(store, key, &record);
    mbedtls_platform_zeroize(&record, sizeof(record));
    return result;
}

esp_err_t wifi_settings_save(nvs_handle_t store, const wifi_credentials_t *value)
{
    return value ? save_credentials(store, home_key, 1, value) : ESP_ERR_INVALID_ARG;
}

esp_err_t wifi_direct_save(nvs_handle_t store, wifi_direct_mode_t mode, const wifi_credentials_t *peer)
{
    switch (mode) {
    case WIFI_DIRECT_OFF: return save_record(store, direct_key, NULL);
    case WIFI_DIRECT_HOST: return save_credentials(store, direct_key, WIFI_DIRECT_HOST, NULL);
    case WIFI_DIRECT_SENSOR:
        return peer ? save_credentials(store, direct_key, WIFI_DIRECT_SENSOR, peer) : ESP_ERR_INVALID_ARG;
    }
    return ESP_ERR_INVALID_ARG;
}

esp_err_t wifi_direct_load(nvs_handle_t store, wifi_direct_mode_t *mode, wifi_config_t *sensor)
{
    wifi_record_t record = {0};
    wifi_credentials_t value = {0};
    size_t size = sizeof(record);
    *mode = WIFI_DIRECT_OFF;
    memset(sensor, 0, sizeof(*sensor));
    esp_err_t result = nvs_get_blob(store, direct_key, &record, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
    else if (result == ESP_OK) {
        if (size == sizeof(record) && record.version == WIFI_DIRECT_HOST) {
            *mode = WIFI_DIRECT_HOST;
        } else if (size == sizeof(record) && record.version == WIFI_DIRECT_SENSOR &&
                   record_credentials(&record, &value)) {
            result = wifi_credentials_config(&value, sensor);
            if (result == ESP_OK) *mode = WIFI_DIRECT_SENSOR;
        } else result = ESP_ERR_INVALID_SIZE;
    }
    mbedtls_platform_zeroize(&record, sizeof(record));
    mbedtls_platform_zeroize(&value, sizeof(value));
    return result;
}

esp_err_t wifi_settings_load(nvs_handle_t store, wifi_config_t *config)
{
    wifi_record_t record = {0}; size_t size = sizeof(record);
    esp_err_t result = nvs_get_blob(store, home_key, &record, &size);
    wifi_credentials_t value = {0};
    memset(config, 0, sizeof(*config));
    if (result == ESP_OK) {
        if (size != sizeof(record) || record.version != 1 || !record_credentials(&record, &value))
            result = ESP_ERR_INVALID_SIZE;
    } else if (result == ESP_ERR_NVS_NOT_FOUND) {
        result = ESP_ERR_NOT_FOUND;
    }
    if (result == ESP_OK) result = wifi_credentials_config(&value, config);
    mbedtls_platform_zeroize(&record, sizeof(record));
    mbedtls_platform_zeroize(&value, sizeof(value));
    return result;
}
