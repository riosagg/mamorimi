#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_efuse.h"
#include "nvs_flash.h"
#include "nvs_sec_provider.h"
#include "user_storage.h"
#include "shadow.h"

enum { LEGACY, SECURE, STATE };
enum { LIVE, IDENTITY, METADATA, DRIVER, OTHER };
enum { SLOTS = 40, HANDLES = 8, COPY = 1, PURGE = 2, READY = 3 };
static const char *const namespaces[] = {"csi_live", "csi_identity", "csi_storage", "nvs.net80211", "other_app"};
static esp_partition_t partitions[] = {
    {.label = "nvs", .address = 0x9000, .size = 0x6000},
    {.label = "nvs_secure", .address = 0x210000, .size = 0x8000},
    {.label = "nvs_state", .address = 0x218000, .size = 0x3000},
};

typedef struct {
    char key[NVS_KEY_NAME_MAX_SIZE];
    int space;
    nvs_type_t type;
    size_t size;
    uint8_t data[4200];
} entry_t;
static entry_t flash[3][SLOTS];
static bool mounted[3], read_locked, write_locked, purpose_locked;
static esp_efuse_purpose_t purpose;
static unsigned provision_calls, secure_mounts, secure_erases, legacy_erases;
static esp_err_t legacy_init_error;
static bool key_data_set;
static uint8_t setting_phase_failure;
static const char *copy_failure;
static bool corrupt_after_unmount, partial_erase, no_erase, wrong_key, burn_failure, burn_then_fail;

typedef struct {
    int partition, space;
    bool open, read_only;
} handle_t;
static handle_t handles[HANDLES];

struct nvs_opaque_iterator_t {
    int partition, space;
    size_t next;
};

static entry_t *find(int partition, int space, const char *key)
{
    for (size_t i = 0; i < SLOTS; ++i) {
        entry_t *entry = &flash[partition][i];
        if (entry->size && entry->space == space && strcmp(entry->key, key) == 0) return entry;
    }
    return NULL;
}

static void store(int partition, int space, const char *key, const void *data, size_t size, nvs_type_t type)
{
    entry_t *entry = find(partition, space, key);
    if (!entry) {
        for (size_t i = 0; i < SLOTS; ++i) {
            if (flash[partition][i].size == 0) {
                entry = &flash[partition][i];
                break;
            }
        }
    }
    assert(entry && size && size <= sizeof(entry->data) && strlen(key) < sizeof(entry->key));
    strcpy(entry->key, key);
    entry->space = space;
    entry->type = type;
    entry->size = size;
    memcpy(entry->data, data, size);
}

static int by_label(const char *label)
{
    for (int i = 0; i < 3; ++i) {
        if (!strcmp(label, partitions[i].label)) return i;
    }
    abort();
}

static uint8_t phase(void)
{
    entry_t *flag = find(STATE, METADATA, "phase1");
    return flag ? flag->data[0] : 0;
}

const esp_partition_t *esp_partition_find_first(esp_partition_type_t type, esp_partition_subtype_t subtype,
                                                const char *label)
{
    assert(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_NVS);
    return &partitions[by_label(label)];
}

esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *out, size_t size)
{
    int index = by_label(partition->label);
    assert(offset + size <= partition->size);
    memset(out, 0xff, size);
    if (offset == 0) {
        for (size_t i = 0; i < SLOTS; ++i) {
            if (flash[index][i].size) ((uint8_t *)out)[0] = 0;
        }
    }
    return ESP_OK;
}

bool esp_efuse_key_block_unused(esp_efuse_block_t block)
{
    assert(block == EFUSE_BLK_KEY5);
    return !key_data_set && purpose == ESP_EFUSE_KEY_PURPOSE_USER && !read_locked && !write_locked && !purpose_locked;
}

esp_efuse_purpose_t esp_efuse_get_key_purpose(esp_efuse_block_t block)
{
    assert(block == EFUSE_BLK_KEY5);
    return purpose;
}

bool esp_efuse_get_key_dis_read(esp_efuse_block_t block)
{
    assert(block == EFUSE_BLK_KEY5);
    return read_locked;
}

bool esp_efuse_get_key_dis_write(esp_efuse_block_t block)
{
    assert(block == EFUSE_BLK_KEY5);
    return write_locked;
}

bool esp_efuse_get_keypurpose_dis_write(esp_efuse_block_t block)
{
    assert(block == EFUSE_BLK_KEY5);
    return purpose_locked;
}

esp_err_t nvs_sec_provider_register_hmac(const nvs_sec_config_hmac_t *cfg, nvs_sec_scheme_t **out)
{
    static nvs_sec_scheme_t scheme;
    assert(cfg->hmac_key_id == HMAC_KEY5);
    *out = &scheme;
    return ESP_OK;
}

esp_err_t nvs_flash_generate_keys_v2(nvs_sec_scheme_t *scheme, nvs_sec_cfg_t *cfg)
{
    assert(scheme && cfg && esp_efuse_key_block_unused(EFUSE_BLK_KEY5) && phase() == COPY);
    ++provision_calls;
    if (burn_failure) return ESP_FAIL;
    purpose = ESP_EFUSE_KEY_PURPOSE_HMAC_UP;
    read_locked = write_locked = purpose_locked = true;
    return burn_then_fail ? ESP_FAIL : ESP_OK;
}

esp_err_t nvs_flash_read_security_cfg_v2(nvs_sec_scheme_t *scheme, nvs_sec_cfg_t *cfg)
{
    assert(scheme && purpose == ESP_EFUSE_KEY_PURPOSE_HMAC_UP && read_locked && write_locked);
    memset(cfg->eky, 0x41, sizeof(cfg->eky));
    memset(cfg->tky, 0x42, sizeof(cfg->tky));
    return ESP_OK;
}

esp_err_t nvs_flash_secure_init_partition(const char *label, nvs_sec_cfg_t *cfg)
{
    assert(by_label(label) == SECURE && cfg->eky[0] == 0x41 && cfg->tky[0] == 0x42);
    if (wrong_key) return ESP_ERR_NVS_XTS_DECR_FAILED;
    ++secure_mounts;
    mounted[SECURE] = true;
    return ESP_OK;
}

esp_err_t nvs_flash_init_partition(const char *label)
{
    int index = by_label(label);
    assert(index != SECURE);
    if (index == LEGACY && legacy_init_error != ESP_OK) {
        esp_err_t err = legacy_init_error;
        legacy_init_error = ESP_OK;
        return err;
    }
    mounted[index] = true;
    return ESP_OK;
}

esp_err_t nvs_flash_deinit_partition(const char *label)
{
    int index = by_label(label);
    assert(mounted[index]);
    mounted[index] = false;
    if (index == SECURE && corrupt_after_unmount) {
        entry_t *token = find(SECURE, LIVE, "telegram_v1");
        assert(token);
        token->data[0] ^= 1;
    }
    return ESP_OK;
}

esp_err_t nvs_flash_erase_partition(const char *label)
{
    int index = by_label(label);
    mounted[index] = false;
    if (index == LEGACY) {
        assert((phase() == PURGE || phase() == READY) && mounted[SECURE] && find(SECURE, METADATA, "snapshot1"));
        ++legacy_erases;
        if (no_erase) return ESP_OK;
        if (partial_erase) {
            flash[LEGACY][0] = (entry_t){0};
            return ESP_FAIL;
        }
    } else {
        assert(index == SECURE && phase() == COPY);
        ++secure_erases;
    }
    memset(flash[index], 0, sizeof(flash[index]));
    return ESP_OK;
}

esp_err_t nvs_open_from_partition(const char *label, const char *name, nvs_open_mode_t mode, nvs_handle_t *out)
{
    int index = by_label(label), space = 0;
    assert(mounted[index]);
    while (space < 4 && strcmp(namespaces[space], name)) ++space;
    assert(space < 4);
    if (mode == NVS_READONLY) {
        bool exists = false;
        for (size_t i = 0; i < SLOTS; ++i) {
            if (flash[index][i].size && flash[index][i].space == space) exists = true;
        }
        if (!exists) return ESP_ERR_NVS_NOT_FOUND;
    }
    for (nvs_handle_t i = 1; i < HANDLES; ++i) {
        if (!handles[i].open) {
            handles[i] = (handle_t){index, space, true, mode == NVS_READONLY};
            *out = i;
            return ESP_OK;
        }
    }
    abort();
}

static handle_t opened(nvs_handle_t handle)
{
    assert(handle > 0 && handle < HANDLES && handles[handle].open);
    return handles[handle];
}

void nvs_close(nvs_handle_t handle)
{
    (void)opened(handle);
    handles[handle].open = false;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *value, size_t *length)
{
    handle_t h = opened(handle);
    entry_t *entry = find(h.partition, h.space, key);
    if (!entry) return ESP_ERR_NVS_NOT_FOUND;
    if (entry->type != NVS_TYPE_BLOB) return ESP_ERR_NVS_TYPE_MISMATCH;
    if (*length < entry->size) return ESP_ERR_NVS_INVALID_LENGTH;
    *length = entry->size;
    memcpy(value, entry->data, entry->size);
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t length)
{
    handle_t h = opened(handle);
    assert(h.partition == SECURE && !h.read_only);
    if (copy_failure && !strcmp(copy_failure, key)) return ESP_FAIL;
    store(h.partition, h.space, key, value, length, NVS_TYPE_BLOB);
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out)
{
    handle_t h = opened(handle);
    entry_t *entry = find(h.partition, h.space, key);
    if (!entry) return ESP_ERR_NVS_NOT_FOUND;
    if (entry->type != NVS_TYPE_U8) return ESP_ERR_NVS_TYPE_MISMATCH;
    *out = entry->data[0];
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    handle_t h = opened(handle);
    assert(h.partition == STATE && h.space == METADATA && !h.read_only);
    if (setting_phase_failure == value) return ESP_FAIL;
    store(h.partition, h.space, key, &value, sizeof(value), NVS_TYPE_U8);
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    assert(!opened(handle).read_only);
    return ESP_OK;
}

esp_err_t nvs_entry_next(nvs_iterator_t *iterator)
{
    nvs_iterator_t it = *iterator;
    ++it->next;
    while (it->next < SLOTS) {
        entry_t *entry = &flash[it->partition][it->next];
        if (entry->size && (it->space < 0 || entry->space == it->space)) return ESP_OK;
        ++it->next;
    }
    free(it);
    *iterator = NULL;
    return ESP_ERR_NVS_NOT_FOUND;
}

esp_err_t nvs_entry_find(const char *label, const char *name, nvs_type_t type, nvs_iterator_t *out)
{
    int index = by_label(label);
    assert(mounted[index] && !name && type == NVS_TYPE_ANY);
    *out = malloc(sizeof(**out));
    assert(*out);
    **out = (struct nvs_opaque_iterator_t){index, -1, SIZE_MAX};
    return nvs_entry_next(out);
}

esp_err_t nvs_entry_find_in_handle(nvs_handle_t handle, nvs_type_t type, nvs_iterator_t *out)
{
    handle_t h = opened(handle);
    assert(type == NVS_TYPE_ANY && h.read_only);
    *out = malloc(sizeof(**out));
    assert(*out);
    **out = (struct nvs_opaque_iterator_t){h.partition, h.space, SIZE_MAX};
    return nvs_entry_next(out);
}

esp_err_t nvs_entry_info(const nvs_iterator_t iterator, nvs_entry_info_t *out)
{
    entry_t *entry = &flash[iterator->partition][iterator->next];
    strcpy(out->namespace_name, namespaces[entry->space]);
    strcpy(out->key, entry->key);
    out->type = entry->type;
    return ESP_OK;
}

void nvs_release_iterator(nvs_iterator_t iterator)
{
    free(iterator);
}

static const char *const live_keys[] = {
    "wifi_cfg1", "wifi_direct1", "telegram_v1", "tg_language1", "tg_remote1", "tg_brief1",
    "viewer_pwd1", "thresholds", "thresholds_v2", "notify_cfg1", "notify_cfg2", "travel_mode1",
    "audit_chg1", "browser_key", "dashboard_tls1", "another_blob",
};
static const char *const identity_keys[] = {"tls_dns3", "setup_key1", "tls_dns1", "tls_dns2"};

static void seed_group(int space, const char *const *keys, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        uint8_t bytes[768];
        memset(bytes, (int)i + space + 1, sizeof(bytes));
        store(LEGACY, space, keys[i], bytes, sizeof(bytes) - i, NVS_TYPE_BLOB);
    }
}

static void expect_group(nvs_handle_t handle, int space, const char *const *keys, size_t count)
{
    assert(opened(handle).partition == SECURE && !opened(handle).read_only);
    for (size_t i = 0; i < count; ++i) {
        uint8_t bytes[768];
        size_t length = sizeof(bytes);
        assert(nvs_get_blob(handle, keys[i], bytes, &length) == ESP_OK && length == sizeof(bytes) - i);
        for (size_t j = 0; j < length; ++j) assert(bytes[j] == i + space + 1);
    }
}

#define GROUP(keys) keys, sizeof(keys) / sizeof((keys)[0])

static void reboot(void)
{
    memset(mounted, 0, sizeof(mounted));
    memset(handles, 0, sizeof(handles));
}

static void fixture(void)
{
    memset(flash, 0, sizeof(flash));
    reboot();
    purpose = ESP_EFUSE_KEY_PURPOSE_USER;
    read_locked = write_locked = purpose_locked = false;
    provision_calls = secure_mounts = secure_erases = legacy_erases = 0;
    legacy_init_error = ESP_OK;
    key_data_set = false;
    setting_phase_failure = 0;
    copy_failure = NULL;
    corrupt_after_unmount = partial_erase = no_erase = wrong_key = burn_failure = burn_then_fail = false;
    seed_group(LIVE, GROUP(live_keys));
    seed_group(IDENTITY, GROUP(identity_keys));
    const char leftover[] = "synthetic driver value";
    store(LEGACY, DRIVER, "sta.pswd", leftover, sizeof(leftover), NVS_TYPE_STR);
}

static nvs_handle_t settings, identity;
static user_storage_status_t status;

static void expect_wait(user_storage_status_t expected)
{
    settings = identity = 0;
    assert(user_storage_open(&settings, &identity, &status) == ESP_OK);
    assert(status == expected && !settings && !identity);
}

static void expect_error(void)
{
    assert(user_storage_open(&settings, &identity, &status) != ESP_OK && status == USER_STORAGE_RECOVERY);
}

static void expect_ready(void)
{
    assert(user_storage_open(&settings, &identity, &status) == ESP_OK && status == USER_STORAGE_READY);
    assert(phase() == READY);
    for (size_t i = 0; i < SLOTS; ++i) assert(flash[LEGACY][i].size == 0);
    assert(opened(settings).partition == SECURE && opened(identity).partition == SECURE);
}

static void expect_preserved(void)
{
    expect_ready();
    expect_group(settings, LIVE, GROUP(live_keys));
    expect_group(identity, IDENTITY, GROUP(identity_keys));
}

static void activation_and_update(void)
{
    fixture();
    expect_wait(USER_STORAGE_ACTIVATION);
    assert(phase() == 0 && provision_calls == 0 && legacy_erases == 0);
    assert(user_storage_activate(true) != ESP_OK && provision_calls == 0);
    assert(user_storage_activate(false) == ESP_OK && provision_calls == 1);
    expect_preserved();
    assert(secure_mounts == 2 && secure_erases == 1 && legacy_erases == 1);
    assert(user_storage_activate(false) != ESP_OK);
    const char changed[] = "replacement Wi-Fi fixture";
    assert(nvs_set_blob(settings, "wifi_cfg1", changed, sizeof(changed)) == ESP_OK);
    reboot();
    expect_ready();
    char saved[32];
    size_t length = sizeof(saved);
    assert(nvs_get_blob(settings, "wifi_cfg1", saved, &length) == ESP_OK && !strcmp(saved, changed));
    assert(provision_calls == 1 && secure_erases == 1 && legacy_erases == 1);
    reboot();
    wrong_key = true;
    expect_error();
    assert(secure_erases == 1 && legacy_erases == 1);
}

static void interruption_before_purge(void)
{
    fixture();
    setting_phase_failure = COPY;
    assert(user_storage_activate(false) != ESP_OK && provision_calls == 0 && phase() == 0);
    setting_phase_failure = 0;
    burn_failure = true;
    assert(user_storage_activate(false) != ESP_OK && provision_calls == 1 && phase() == COPY);
    reboot();
    expect_wait(USER_STORAGE_ACTIVATION);
    assert(provision_calls == 1 && legacy_erases == 0);
    burn_failure = false;
    burn_then_fail = true;
    assert(user_storage_activate(false) != ESP_OK && provision_calls == 2 && phase() == COPY);
    reboot();
    copy_failure = "telegram_v1";
    expect_error();
    assert(legacy_erases == 0 && find(LEGACY, LIVE, "telegram_v1"));
    reboot();
    copy_failure = NULL;
    corrupt_after_unmount = true;
    expect_error();
    assert(legacy_erases == 0 && phase() == COPY);
    reboot();
    corrupt_after_unmount = false;
    setting_phase_failure = PURGE;
    expect_error();
    assert(legacy_erases == 0 && phase() == COPY);
    reboot();
    setting_phase_failure = 0;
    expect_preserved();
    assert(provision_calls == 2 && legacy_erases == 1);
}

static void interruption_during_purge(void)
{
    fixture();
    assert(user_storage_activate(false) == ESP_OK);
    no_erase = true;
    expect_error();
    assert(phase() == PURGE && legacy_erases == 1);
    reboot();
    no_erase = false;
    partial_erase = true;
    expect_error();
    assert(!find(LEGACY, LIVE, "wifi_cfg1") && phase() == PURGE);
    reboot();
    partial_erase = false;
    entry_t *token = find(SECURE, LIVE, "telegram_v1");
    assert(token);
    token->data[0] ^= 1;
    expect_error();
    assert(secure_erases == 1 && legacy_erases == 2);
    token->data[0] ^= 1;
    reboot();
    setting_phase_failure = READY;
    expect_error();
    assert(phase() == PURGE && !find(LEGACY, DRIVER, "sta.pswd"));
    reboot();
    setting_phase_failure = 0;
    expect_preserved();
    assert(secure_erases == 1 && provision_calls == 1);
}

static void new_board_and_recovery(void)
{
    fixture();
    memset(flash[LEGACY], 0, sizeof(flash[LEGACY]));
    expect_wait(USER_STORAGE_ACTIVATION);
    assert(user_storage_activate(false) == ESP_OK);
    expect_ready();
    reboot();
    memset(flash, 0, sizeof(flash));
    expect_wait(USER_STORAGE_REUSE);
    assert(user_storage_activate(false) != ESP_OK && provision_calls == 1);
    assert(user_storage_activate(true) == ESP_OK);
    expect_ready();
    assert(provision_calls == 1);
    reboot();
    memset(flash[SECURE], 0, sizeof(flash[SECURE]));
    expect_error();
    assert(secure_erases == 2 && legacy_erases == 2);
}

static void inconsistent_configuration(void)
{
    fixture();
    partitions[SECURE].size = 0x4000;
    expect_error();
    assert(user_storage_activate(false) != ESP_OK && provision_calls == 0);
    partitions[SECURE].size = 0x8000;
    purpose = ESP_EFUSE_KEY_PURPOSE_HMAC_UP;
    expect_error();
    read_locked = write_locked = purpose_locked = true;
    expect_error(); // A foreign key must not be silently accepted with legacy settings.
    assert(user_storage_activate(true) != ESP_OK && provision_calls == 0);
    purpose = ESP_EFUSE_KEY_PURPOSE_USER;
    read_locked = write_locked = purpose_locked = false;
    const uint8_t unknown_value = 5;
    store(LEGACY, LIVE, "unknown_type", &unknown_value, sizeof(unknown_value), NVS_TYPE_U8);
    assert(user_storage_activate(false) == ESP_ERR_NOT_SUPPORTED && provision_calls == 0);
    assert(legacy_erases == 0 && secure_erases == 0 && phase() == 0);
}

static void legacy_driver_recovery(void)
{
    fixture();
    legacy_init_error = ESP_ERR_NVS_NO_FREE_PAGES;
    assert(user_storage_activate(false) == ESP_ERR_NVS_NO_FREE_PAGES);
    assert(phase() == 0 && legacy_erases == 0 && provision_calls == 0);
    assert(user_storage_activate(false) == ESP_OK);
    expect_preserved();
    unsigned erases = legacy_erases;
    const esp_err_t recoverable[] = {ESP_ERR_NVS_NO_FREE_PAGES, ESP_ERR_NVS_NEW_VERSION_FOUND};
    for (size_t i = 0; i < sizeof(recoverable)/sizeof(recoverable[0]); ++i) {
        reboot();
        legacy_init_error = recoverable[i];
        expect_preserved();
        ++erases;
        assert(legacy_erases == erases && secure_erases == 1 && provision_calls == 1);
    }
    reboot();
    legacy_init_error = ESP_FAIL;
    expect_error();
    assert(legacy_erases == erases);
    reboot();
    expect_preserved();
}

bool load_storage_copy(bool *blank)
{
    *blank = true;
    for (size_t i = 0; i < SLOTS; ++i) if (flash[STATE][i].size) *blank = false;
    return true;
}

static void ram_preflight(void)
{
    fixture();
    assert(!strcmp(storage_check_verdict(), "activation") && !provision_calls);
    store(LEGACY, OTHER, "unrelated", "dummy", 6, NVS_TYPE_BLOB);
    assert(!strcmp(storage_check_verdict(), "occupied"));
    assert(user_storage_activate(false) == ESP_ERR_NOT_SUPPORTED && !legacy_erases && !provision_calls);
    key_data_set = true;
    assert(!strcmp(storage_check_verdict(), "key") && !provision_calls);
    fixture();
    store(STATE, DRIVER, "foreign", "x", 2, NVS_TYPE_BLOB);
    assert(!strcmp(storage_check_verdict(), "occupied"));
    fixture();
    assert(user_storage_activate(false) == ESP_OK);
    reboot();
    assert(!strcmp(storage_check_verdict(), "ready") && provision_calls == 1);
    reboot();
    find(SECURE, METADATA, "snapshot1")->size = 0;
    assert(!strcmp(storage_check_verdict(), "occupied"));
    reboot();
    memset(flash, 0, sizeof(flash));
    assert(!strcmp(storage_check_verdict(), "reuse") && provision_calls == 1);
}

int main(void)
{
    activation_and_update();
    interruption_before_purge();
    interruption_during_purge();
    new_board_and_recovery();
    legacy_driver_recovery();
    inconsistent_configuration();
    ram_preflight();
    puts("Storage migration: exact settings and identity, activation gate, reflash, interrupted copy/erase, failed verification, preflight, and recovery passed");
}
