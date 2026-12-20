#include <stdint.h>
#include <string.h>
#include "reader.h"
#include "esp_partition.h"
#include "shadow.h"

// Test the proposed partition layout even when the old table is missing.
// Only this initial read touches flash. Every subsequent mutation is RAM-only.
static const esp_partition_t regions[] = {
    {.label="nvs", .address=0x9000, .size=0x6000},
    {.label="nvs_secure", .address=0x210000, .size=0x8000},
    {.label="nvs_state", .address=0x218000, .size=0x3000},
};
static _Alignas(4) uint8_t legacy[0x6000], secure[0x8000], state[0x3000];
static uint8_t *const copies[] = {legacy, secure, state};

bool load_storage_copy(bool *state_blank)
{
    for (size_t i = 0; i < sizeof(regions)/sizeof(regions[0]); ++i) {
        if (!read_storage_region(copies[i], regions[i].address, regions[i].size)) return false;
    }
    *state_blank = true;
    for (size_t i = 0; i < sizeof(state); ++i) {
        if (state[i] != 0xff) { *state_blank = false; break; }
    }
    return true;
}

const esp_partition_t *__wrap_esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype, const char *label)
{
    if (type != ESP_PARTITION_TYPE_DATA || subtype != ESP_PARTITION_SUBTYPE_DATA_NVS || !label) return NULL;
    for (size_t i = 0; i < sizeof(regions)/sizeof(regions[0]); ++i) {
        if (!strcmp(regions[i].label, label)) return &regions[i];
    }
    return NULL;
}

static uint8_t *slice(const esp_partition_t *region, size_t offset, size_t size)
{
    for (size_t i = 0; i < sizeof(regions)/sizeof(regions[0]); ++i) {
        if (region == &regions[i] && offset <= region->size && size <= region->size - offset)
            return copies[i] + offset;
    }
    return NULL;
}

esp_err_t __wrap_esp_partition_read(const esp_partition_t *p, size_t off, void *dest, size_t size)
{
    uint8_t *bytes = slice(p, off, size);
    if (!bytes) return ESP_ERR_INVALID_ARG;
    memcpy(dest, bytes, size);
    return ESP_OK;
}

esp_err_t __wrap_esp_partition_read_raw(const esp_partition_t *p, size_t off, void *dest, size_t size)
{
    return __wrap_esp_partition_read(p, off, dest, size);
}

esp_err_t __wrap_esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t size)
{
    uint8_t *bytes = slice(p, off, size);
    if (!bytes) return ESP_ERR_INVALID_ARG;
    const uint8_t *input = src;
    for (size_t i = 0; i < size; ++i) bytes[i] &= input[i];
    return ESP_OK;
}

esp_err_t __wrap_esp_partition_write_raw(const esp_partition_t *p, size_t off, const void *src, size_t size)
{
    return __wrap_esp_partition_write(p, off, src, size);
}

esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t size)
{
    uint8_t *bytes = slice(p, off, size);
    if (!bytes || off % 4096 || size % 4096) return ESP_ERR_INVALID_ARG;
    memset(bytes, 0xff, size);
    return ESP_OK;
}
