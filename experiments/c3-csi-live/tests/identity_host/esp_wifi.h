#pragma once
#include <stdbool.h>
#include <stdint.h>
#define WIFI_AUTH_WPA2_PSK 3
typedef struct { struct {uint8_t ssid[32],password[64];struct{int authmode;}threshold;struct{bool capable;}pmf_cfg;}sta;} wifi_config_t;
