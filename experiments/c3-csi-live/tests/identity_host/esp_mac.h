#pragma once
#include "esp_err.h"
#define ESP_MAC_WIFI_STA 1
#define ESP_MAC_WIFI_SOFTAP 2
int esp_read_mac(uint8_t *,int);
