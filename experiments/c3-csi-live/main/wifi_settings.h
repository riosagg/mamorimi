/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once
#include <stdbool.h>
#include "esp_wifi.h"
#include "nvs.h"

typedef struct { char ssid[33], password[65]; } wifi_credentials_t;
typedef enum { WIFI_DIRECT_OFF, WIFI_DIRECT_HOST, WIFI_DIRECT_SENSOR } wifi_direct_mode_t;
// The direct pair uses its own subnet while the temporary setup AP is active.
#define WIFI_DIRECT_GATEWAY "192.168.8.1"
#define WIFI_DIRECT_SENSOR_IP "192.168.8.250"
#define WIFI_DIRECT_SSID_PREFIX "mamorimi-direct-"
bool wifi_credentials_valid(const wifi_credentials_t *value);
bool wifi_credentials_from_config(const wifi_config_t *config, wifi_credentials_t *value);
esp_err_t wifi_credentials_config(const wifi_credentials_t *value, wifi_config_t *config);
esp_err_t wifi_settings_load(nvs_handle_t store, wifi_config_t *config);
esp_err_t wifi_settings_save(nvs_handle_t store, const wifi_credentials_t *value);
esp_err_t wifi_direct_load(nvs_handle_t store, wifi_direct_mode_t *mode, wifi_config_t *sensor);
esp_err_t wifi_direct_save(nvs_handle_t store, wifi_direct_mode_t mode, const wifi_credentials_t *peer);
