#include "g2_identity.h"

#include <stdbool.h>
#include <string.h>

#include "esp_efuse.h"
#include "esp_efuse_chip.h"
#include "mbedtls/platform_util.h"
#include "sdkconfig.h"

static esp_efuse_block_t key_block(hmac_key_id_t slot)
{
    return (esp_efuse_block_t)(EFUSE_BLK_KEY0 + slot);
}

static bool uses_hmac_up(hmac_key_id_t slot)
{
    return esp_efuse_get_key_purpose(key_block(slot)) == ESP_EFUSE_KEY_PURPOSE_HMAC_UP;
}

static bool is_protected(hmac_key_id_t slot)
{
    const esp_efuse_block_t block = key_block(slot);
    return esp_efuse_get_key_dis_read(block) && esp_efuse_get_key_dis_write(block) &&
           esp_efuse_get_keypurpose_dis_write(block);
}

esp_err_t g2_key_slot(hmac_key_id_t preferred, hmac_key_id_t *slot)
{
#ifdef CONFIG_EFUSE_VIRTUAL
    return ESP_ERR_NOT_SUPPORTED;
#endif
    if (preferred < HMAC_KEY_MAX && uses_hmac_up(preferred)) {
        if (!is_protected(preferred)) {
            return ESP_ERR_INVALID_STATE;
        }
        *slot = preferred;
        return ESP_OK;
    }
    hmac_key_id_t found = HMAC_KEY_MAX;
    for (hmac_key_id_t candidate = HMAC_KEY0; candidate < HMAC_KEY_MAX; ++candidate) {
        if (uses_hmac_up(candidate)) {
            if (found != HMAC_KEY_MAX || !is_protected(candidate)) {
                return ESP_ERR_INVALID_STATE;
            }
            found = candidate;
        }
    }
    if (found == HMAC_KEY_MAX) {
        return ESP_ERR_NOT_FOUND;
    }
    *slot = found;
    return ESP_OK;
}

esp_err_t g2_identity_read(hmac_key_id_t slot, uint8_t material[G2_IDENTITY_SIZE])
{
    // tools/g2-setup-label.py と同じ導出。NVS の暗号鍵とは異なるメッセージを使う。
    static const char ap_domain[] = "mimamori:g2:ap:v1";
    static const char admin_domain[] = "mimamori:g2:admin:v1";
    uint8_t digest[32];
    esp_err_t err = esp_hmac_calculate(slot, ap_domain, sizeof(ap_domain) - 1, digest);
    if (err == ESP_OK) {
        memcpy(material, digest, G2_AP_MATERIAL_SIZE);
        err = esp_hmac_calculate(slot, admin_domain, sizeof(admin_domain) - 1, digest);
    }
    if (err == ESP_OK) {
        memcpy(material + G2_AP_MATERIAL_SIZE, digest, G2_ADMIN_MATERIAL_SIZE);
    } else {
        mbedtls_platform_zeroize(material, G2_IDENTITY_SIZE);
    }
    mbedtls_platform_zeroize(digest, sizeof(digest));
    return err;
}

void g2_encode_hex(const uint8_t *bytes, size_t size, char *output)
{
    static const char alphabet[] = "0123456789abcdef";
    for (size_t i = 0; i < size; ++i) {
        output[2 * i] = alphabet[bytes[i] >> 4];
        output[2 * i + 1] = alphabet[bytes[i] & 0xf];
    }
}
