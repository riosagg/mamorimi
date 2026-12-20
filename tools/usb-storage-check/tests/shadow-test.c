#include <assert.h>
#include <string.h>
#include "reader.h"
#include "esp_partition.h"
#include "shadow.h"

static bool fresh, fail_read;
static unsigned reads;
bool read_storage_region(void *dest, uint32_t offset, uint32_t size)
{
    assert((offset == 0x9000 && size == 0x6000) || (offset == 0x210000 && size == 0x8000) ||
           (offset == 0x218000 && size == 0x3000));
    ++reads;
    if (fail_read) return false;
    memset(dest, fresh ? 0xff : 0xac, size);
    return true;
}
const esp_partition_t *__wrap_esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char *);
esp_err_t __wrap_esp_partition_read(const esp_partition_t *, size_t, void *, size_t);
esp_err_t __wrap_esp_partition_write(const esp_partition_t *, size_t, const void *, size_t);
esp_err_t __wrap_esp_partition_erase_range(const esp_partition_t *, size_t, size_t);

int main(void)
{
    const esp_partition_t *p = __wrap_esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
    assert(p && p->address == 0x9000);
    bool blank;
    fail_read = true;
    assert(!load_storage_copy(&blank));
    fail_read = false;
    fresh = true;
    assert(load_storage_copy(&blank) && blank);
    fresh = false;
    assert(load_storage_copy(&blank) && !blank);
    unsigned physical_reads = reads;
    uint8_t value = 0;
    assert(__wrap_esp_partition_write(p, 0, &value, 1) == ESP_OK);
    assert(__wrap_esp_partition_read(p, 0, &value, 1) == ESP_OK && value == 0);
    assert(__wrap_esp_partition_erase_range(p, 0, 4096) == ESP_OK);
    assert(__wrap_esp_partition_read(p, 0, &value, 1) == ESP_OK && value == 255);
    assert(__wrap_esp_partition_write(p, SIZE_MAX, &value, 1) != ESP_OK);
    assert(__wrap_esp_partition_erase_range(p, 1, 4096) != ESP_OK);
    assert(reads == physical_reads);
    assert(load_storage_copy(&blank));
    assert(__wrap_esp_partition_read(p, 0, &value, 1) == ESP_OK && value == 0xac);
}
