#include "reader.h"
#include "esp_rom_efuse.h"
#include "esp_rom_spiflash.h"

// The standard RAM application flash startup assumes a 2 MiB window. Use
// the ROM read interface directly for the 4 MiB layout, including on blank boards.
bool prepare_storage_reader(void)
{
    esp_rom_spiflash_attach(esp_rom_efuse_get_flash_gpio_info(), false);
    return esp_rom_spiflash_config_param(g_rom_flashchip.device_id, 4 * 1024 * 1024,
                                         0x10000, 0x1000, 0x100, 0xffff) == ESP_ROM_SPIFLASH_RESULT_OK;
}
bool read_storage_region(void *dest, uint32_t address, uint32_t size)
{
    return esp_rom_spiflash_read(address, dest, size) == ESP_ROM_SPIFLASH_RESULT_OK;
}
