#pragma once

#include <stdint.h>

#include "esp_hmac.h"

#define G2_AP_MATERIAL_SIZE 22
#define G2_ADMIN_MATERIAL_SIZE 10
#define G2_IDENTITY_SIZE (G2_AP_MATERIAL_SIZE + G2_ADMIN_MATERIAL_SIZE)

// HMAC_KEY_MAX を指定すると、一意に特定できる保護済み鍵だけを選ぶ。
esp_err_t g2_key_slot(hmac_key_id_t preferred, hmac_key_id_t *slot);
esp_err_t g2_identity_read(hmac_key_id_t slot, uint8_t material[G2_IDENTITY_SIZE]);
void g2_encode_hex(const uint8_t *bytes, size_t size, char *output);
