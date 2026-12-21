/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "storage_key.h"

#include "esp_efuse.h"
#include "mbedtls/platform_util.h"
#include "nvs_flash.h"
#include "nvs_sec_provider.h"
#include "sdkconfig.h"

// The default NVS must stay readable during migration. Its automatic key
// generation path would also bypass the explicit USB activation.
#ifdef CONFIG_NVS_ENCRYPTION
#error "Use explicit HMAC protection for the mamorimi settings partition"
#endif

storage_key_state_t storage_key_state(void)
{
    if (esp_efuse_key_block_unused(EFUSE_BLK_KEY5)) return STORAGE_KEY_EMPTY;
    if (esp_efuse_get_key_purpose(EFUSE_BLK_KEY5) == ESP_EFUSE_KEY_PURPOSE_HMAC_UP &&
        esp_efuse_get_key_dis_read(EFUSE_BLK_KEY5) &&
        esp_efuse_get_key_dis_write(EFUSE_BLK_KEY5) &&
        esp_efuse_get_keypurpose_dis_write(EFUSE_BLK_KEY5)) {
        return STORAGE_KEY_PROTECTED;
    }
    return STORAGE_KEY_UNAVAILABLE;
}

static esp_err_t scheme_get(nvs_sec_scheme_t **out)
{
    static nvs_sec_scheme_t *scheme;
    const nvs_sec_config_hmac_t config = {.hmac_key_id = HMAC_KEY5};
    if (scheme == NULL) {
        esp_err_t err = nvs_sec_provider_register_hmac(&config, &scheme);
        if (err != ESP_OK) return err;
    }
    *out = scheme;
    return ESP_OK;
}

esp_err_t storage_key_provision(void)
{
    if (storage_key_state() != STORAGE_KEY_EMPTY) return ESP_ERR_INVALID_STATE;
    nvs_sec_scheme_t *scheme;
    esp_err_t err = scheme_get(&scheme);
    if (err != ESP_OK) return err;
    nvs_sec_cfg_t config = {0};
    err = nvs_flash_generate_keys_v2(scheme, &config);
    mbedtls_platform_zeroize(&config, sizeof(config));
    if (err == ESP_OK && storage_key_state() != STORAGE_KEY_PROTECTED) {
        return ESP_ERR_INVALID_STATE;
    }
    return err;
}

esp_err_t storage_key_mount(const char *partition)
{
    if (storage_key_state() != STORAGE_KEY_PROTECTED) return ESP_ERR_INVALID_STATE;
    nvs_sec_scheme_t *scheme;
    esp_err_t err = scheme_get(&scheme);
    if (err != ESP_OK) return err;
    nvs_sec_cfg_t config = {0};
    err = nvs_flash_read_security_cfg_v2(scheme, &config);
    if (err == ESP_OK) err = nvs_flash_secure_init_partition(partition, &config);
    mbedtls_platform_zeroize(&config, sizeof(config));
    return err;
}
