// Guard the physical write APIs as well as redirecting NVS operations to RAM.
#include "esp_efuse.h"
#include "esp_flash.h"

esp_err_t __wrap_esp_efuse_write_key(esp_efuse_block_t block, esp_efuse_purpose_t purpose, const void *key, size_t size)
{
    return ESP_ERR_NOT_ALLOWED;
}
esp_err_t __wrap_esp_flash_write(esp_flash_t *chip, const void *data, uint32_t address, uint32_t size)
{
    return ESP_ERR_NOT_ALLOWED;
}
esp_err_t __wrap_esp_flash_write_encrypted(esp_flash_t *chip, uint32_t address, const void *data, uint32_t size)
{
    return ESP_ERR_NOT_ALLOWED;
}
esp_err_t __wrap_esp_flash_erase_chip(esp_flash_t *chip)
{
    return ESP_ERR_NOT_ALLOWED;
}
esp_err_t __wrap_esp_flash_erase_region(esp_flash_t *chip, uint32_t offset, uint32_t size)
{
    return ESP_ERR_NOT_ALLOWED;
}
