#include "nvs_flash.h"
#include "storage_key.h"
#include "user_storage.h"
#include "shadow.h"

const char *storage_check_verdict(void)
{
    bool blank;
    if (storage_key_state() == STORAGE_KEY_UNAVAILABLE) return "key";
    if (!load_storage_copy(&blank)) return "unreadable";
    if (!blank) {
        // Recognition must precede opening the namespace with write access.
        nvs_handle_t record;
        if (nvs_flash_init_partition("nvs_state") != ESP_OK ||
            nvs_open_from_partition("nvs_state", "csi_storage", NVS_READONLY, &record) != ESP_OK)
            return "occupied";
        nvs_close(record);
    }
    nvs_handle_t settings, identity;
    user_storage_status_t status;
    if (user_storage_open(&settings, &identity, &status) != ESP_OK) return "occupied";
    if (status == USER_STORAGE_READY) {
        nvs_close(settings);
        nvs_close(identity);
        return "ready";
    }
    if (user_storage_check_legacy() != ESP_OK) return "occupied";
    if (status == USER_STORAGE_ACTIVATION) return "activation";
    if (status == USER_STORAGE_REUSE) return "reuse";
    return "unreadable";
}
