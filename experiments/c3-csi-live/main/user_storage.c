/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "user_storage.h"

#include <stdlib.h>
#include <string.h>

#include "esp_partition.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"
#include "nvs_flash.h"
#include "storage_key.h"

static const char legacy[] = "nvs";
static const char secure[] = "nvs_secure";
static const char state_partition[] = "nvs_state";
static const char state_namespace[] = "csi_storage";
static const char phase_key[] = "phase1";
static const char snapshot_key[] = "snapshot1";
static const char *const user_namespaces[] = {"csi_live", "csi_identity"};

enum { PHASE_NEW, PHASE_COPY, PHASE_PURGE, PHASE_READY };
enum { DIGEST_BYTES = 32, MAX_KEYS = 64, MAX_BLOB_BYTES = 4096 };
typedef char key_name_t[NVS_KEY_NAME_MAX_SIZE];

static const esp_partition_t *nvs_partition(const char *label)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, label);
}

static bool at_address(const char *label, uint32_t address, size_t size)
{
    const esp_partition_t *partition = nvs_partition(label);
    return partition && partition->address == address && partition->size == size && !partition->encrypted;
}

static esp_err_t open_state(nvs_handle_t *handle, uint8_t *phase)
{
    if (!at_address(legacy, 0x9000, 0x6000) ||
        !at_address(secure, 0x210000, 0x8000) ||
        !at_address(state_partition, 0x218000, 0x3000)) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_flash_init_partition(state_partition);
    if (err != ESP_OK) return err;
    err = nvs_open_from_partition(state_partition, state_namespace, NVS_READWRITE, handle);
    if (err != ESP_OK) return err;
    err = nvs_get_u8(*handle, phase_key, phase);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *phase = PHASE_NEW;
        return ESP_OK;
    }
    if (err == ESP_OK && *phase >= PHASE_COPY && *phase <= PHASE_READY) return ESP_OK;
    nvs_close(*handle);
    return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
}

static esp_err_t save_phase(nvs_handle_t state, uint8_t phase)
{
    esp_err_t err = nvs_set_u8(state, phase_key, phase);
    return err == ESP_OK ? nvs_commit(state) : err;
}

static esp_err_t check_blank(const char *label, bool *blank)
{
    const esp_partition_t *partition = nvs_partition(label);
    if (!partition) return ESP_ERR_NOT_FOUND;
    uint8_t chunk[256];
    *blank = true;
    for (size_t offset = 0; offset < partition->size && *blank; offset += sizeof(chunk)) {
        esp_err_t err = esp_partition_read(partition, offset, chunk, sizeof(chunk));
        if (err != ESP_OK) {
            mbedtls_platform_zeroize(chunk, sizeof(chunk));
            return err;
        }
        for (size_t i = 0; i < sizeof(chunk); ++i) {
            if (chunk[i] != 0xff) {
                *blank = false;
                break;
            }
        }
    }
    mbedtls_platform_zeroize(chunk, sizeof(chunk));
    return ESP_OK;
}

static esp_err_t activation_status(uint8_t phase, user_storage_status_t *status)
{
    // An unexplained protected partition must never be overwritten.
    bool blank;
    esp_err_t err = check_blank(secure, &blank);
    if (err != ESP_OK) return err;
    if (!blank) return ESP_ERR_INVALID_STATE;
    switch (storage_key_state()) {
    case STORAGE_KEY_EMPTY:
        *status = USER_STORAGE_ACTIVATION;
        return ESP_OK;
    case STORAGE_KEY_PROTECTED:
        // After a full flash erase, the existing eFuse key can be explicitly
        // reused on this board, with no legacy data or new eFuse writes.
        if (phase != PHASE_NEW) return ESP_ERR_INVALID_STATE;
        err = check_blank(legacy, &blank);
        if (err != ESP_OK) return err;
        if (!blank) return ESP_ERR_INVALID_STATE;
        *status = USER_STORAGE_REUSE;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_STATE;
    }
}

static int compare_keys(const void *left, const void *right)
{
    return strcmp(left, right);
}

static esp_err_t collect_keys(nvs_handle_t handle, key_name_t *keys, size_t *count)
{
    nvs_iterator_t iterator = NULL;
    esp_err_t err = nvs_entry_find_in_handle(handle, NVS_TYPE_ANY, &iterator);
    while (err == ESP_OK) {
        nvs_entry_info_t info;
        err = nvs_entry_info(iterator, &info);
        if (err != ESP_OK) break;
        if (info.type != NVS_TYPE_BLOB || *count == MAX_KEYS) {
            err = ESP_ERR_NOT_SUPPORTED;
            break;
        }
        memcpy(keys[(*count)++], info.key, sizeof(info.key));
        err = nvs_entry_next(&iterator);
    }
    nvs_release_iterator(iterator);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

static esp_err_t hash_blob(mbedtls_sha256_context *hash, nvs_handle_t source, nvs_handle_t destination,
                          const char *key, uint8_t *buffer)
{
    size_t size = MAX_BLOB_BYTES;
    esp_err_t err = nvs_get_blob(source, key, buffer, &size);
    if (err != ESP_OK) return err;
    if (size == 0 || size > MAX_BLOB_BYTES) return ESP_ERR_INVALID_SIZE;
    // With sorted keys, length and namespace framing makes the snapshot
    // independent of NVS allocation and compaction order.
    uint8_t length[] = {(uint8_t)size, (uint8_t)(size >> 8)};
    if (mbedtls_sha256_update(hash, (const uint8_t *)key, strlen(key) + 1) ||
        mbedtls_sha256_update(hash, length, sizeof(length)) ||
        mbedtls_sha256_update(hash, buffer, size)) return ESP_FAIL;
    return destination ? nvs_set_blob(destination, key, buffer, size) : ESP_OK;
}

static esp_err_t snapshot_namespace(mbedtls_sha256_context *hash, const char *partition, const char *name,
                                    bool copy, key_name_t *keys, uint8_t *buffer)
{
    nvs_handle_t source, destination = 0;
    if (mbedtls_sha256_update(hash, (const uint8_t *)name, strlen(name) + 1)) return ESP_FAIL;
    esp_err_t err = nvs_open_from_partition(partition, name, NVS_READONLY, &source);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        const uint8_t empty_count = 0;
        return mbedtls_sha256_update(hash, &empty_count, sizeof(empty_count)) == 0 ? ESP_OK : ESP_FAIL;
    }
    if (err != ESP_OK) return err;
    size_t count = 0;
    err = collect_keys(source, keys, &count);
    const uint8_t key_count = (uint8_t)count;
    if (err == ESP_OK && mbedtls_sha256_update(hash, &key_count, sizeof(key_count))) err = ESP_FAIL;
    if (err == ESP_OK && copy && count != 0) {
        err = nvs_open_from_partition(secure, name, NVS_READWRITE, &destination);
    }
    if (err == ESP_OK) {
        qsort(keys, count, sizeof(*keys), compare_keys);
        for (size_t i = 0; i < count && err == ESP_OK; ++i) {
            err = i && !strcmp(keys[i - 1], keys[i]) ? ESP_ERR_INVALID_STATE
                : hash_blob(hash, source, destination, keys[i], buffer);
        }
    }
    if (destination) {
        if (err == ESP_OK) err = nvs_commit(destination);
        nvs_close(destination);
    }
    nvs_close(source);
    return err;
}

static esp_err_t snapshot(const char *partition, bool copy, uint8_t digest[DIGEST_BYTES])
{
    key_name_t *keys = malloc(MAX_KEYS * sizeof(*keys));
    uint8_t *buffer = malloc(MAX_BLOB_BYTES);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (keys && buffer) {
        mbedtls_sha256_context hash;
        mbedtls_sha256_init(&hash);
        err = mbedtls_sha256_starts(&hash, 0) == 0 ? ESP_OK : ESP_FAIL;
        for (size_t i = 0; i < sizeof(user_namespaces) / sizeof(user_namespaces[0]) && err == ESP_OK; ++i) {
            err = snapshot_namespace(&hash, partition, user_namespaces[i], copy, keys, buffer);
        }
        if (err == ESP_OK && mbedtls_sha256_finish(&hash, digest)) err = ESP_FAIL;
        mbedtls_sha256_free(&hash);
    }
    if (buffer) mbedtls_platform_zeroize(buffer, MAX_BLOB_BYTES);
    free(buffer);
    free(keys);
    return err;
}

static esp_err_t write_snapshot(const uint8_t digest[DIGEST_BYTES])
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(secure, state_namespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(handle, snapshot_key, digest, DIGEST_BYTES);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

static esp_err_t check_snapshot(bool before_erasing_legacy)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open_from_partition(secure, state_namespace, NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    uint8_t expected[DIGEST_BYTES], actual[DIGEST_BYTES];
    size_t size = sizeof(expected);
    err = nvs_get_blob(handle, snapshot_key, expected, &size);
    nvs_close(handle);
    if (err == ESP_OK && size != sizeof(expected)) err = ESP_ERR_INVALID_SIZE;
    if (err == ESP_OK && before_erasing_legacy) {
        err = snapshot(secure, false, actual);
        if (err == ESP_OK && memcmp(expected, actual, sizeof(expected))) err = ESP_ERR_INVALID_STATE;
    }
    mbedtls_platform_zeroize(expected, sizeof(expected));
    mbedtls_platform_zeroize(actual, sizeof(actual));
    return err;
}

static esp_err_t open_legacy_for_migration(void)
{
    esp_err_t err = nvs_flash_init_partition(legacy);
    if (err != ESP_OK) return err;
    // Migration will erase the whole old partition. Refuse any application's
    // entries that we do not copy. The two SDK namespaces contain driver data.
    nvs_iterator_t it = NULL;
    err = nvs_entry_find(legacy, NULL, NVS_TYPE_ANY, &it);
    while (err == ESP_OK) {
        nvs_entry_info_t info;
        err = nvs_entry_info(it, &info);
        if (err != ESP_OK) break;
        if (strcmp(info.namespace_name, user_namespaces[0]) && strcmp(info.namespace_name, user_namespaces[1]) &&
            strcmp(info.namespace_name, "nvs.net80211") && strcmp(info.namespace_name, "phy")) {
            err = ESP_ERR_NOT_SUPPORTED;
            break;
        }
        err = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

static esp_err_t copy_legacy(void)
{
    // PHASE_COPY guarantees that the legacy settings have not been erased.
    esp_err_t err = open_legacy_for_migration();
    if (err == ESP_OK) err = nvs_flash_erase_partition(secure);
    if (err == ESP_OK) err = storage_key_mount(secure);
    uint8_t digest[DIGEST_BYTES];
    if (err == ESP_OK) err = snapshot(legacy, true, digest);
    if (err == ESP_OK) err = write_snapshot(digest);
    mbedtls_platform_zeroize(digest, sizeof(digest));
    if (err == ESP_OK) err = nvs_flash_deinit_partition(secure);
    return err;
}

static esp_err_t erase_legacy(void)
{
    esp_err_t err = nvs_flash_erase_partition(legacy);
    bool blank;
    if (err == ESP_OK) err = check_blank(legacy, &blank);
    return err == ESP_OK && !blank ? ESP_ERR_INVALID_STATE : err;
}

static esp_err_t open_ready_settings(nvs_handle_t *settings, nvs_handle_t *identity)
{
    // READY is durable and the encrypted snapshot marker was read successfully.
    // The default NVS now holds only driver data. Never apply this recovery during migration.
    esp_err_t err = nvs_flash_init_partition(legacy);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = erase_legacy();
        if (err == ESP_OK) err = nvs_flash_init_partition(legacy);
    }
    if (err != ESP_OK) return err;
    err = nvs_open_from_partition(secure, user_namespaces[0], NVS_READWRITE, settings);
    if (err != ESP_OK) return err;
    err = nvs_open_from_partition(secure, user_namespaces[1], NVS_READWRITE, identity);
    if (err != ESP_OK) nvs_close(*settings);
    return err;
}

esp_err_t user_storage_open(nvs_handle_t *settings, nvs_handle_t *identity,
                            user_storage_status_t *status)
{
    *status = USER_STORAGE_RECOVERY;
    nvs_handle_t state;
    uint8_t phase;
    esp_err_t err = open_state(&state, &phase);
    if (err != ESP_OK) return err;
    storage_key_state_t key = storage_key_state();
    if (phase == PHASE_NEW || (phase == PHASE_COPY && key == STORAGE_KEY_EMPTY)) {
        err = activation_status(phase, status);
        nvs_close(state);
        return err;
    }
    if (key != STORAGE_KEY_PROTECTED) {
        nvs_close(state);
        return ESP_ERR_INVALID_STATE;
    }
    if (phase == PHASE_COPY) err = copy_legacy();
    if (err == ESP_OK) err = storage_key_mount(secure);
    if (err == ESP_OK) err = check_snapshot(phase != PHASE_READY);
    if (err == ESP_OK && phase == PHASE_COPY) err = save_phase(state, PHASE_PURGE);
    if (err == ESP_OK && phase != PHASE_READY) err = erase_legacy();
    if (err == ESP_OK && phase != PHASE_READY) err = save_phase(state, PHASE_READY);
    nvs_close(state);
    if (err == ESP_OK) err = open_ready_settings(settings, identity);
    if (err == ESP_OK) *status = USER_STORAGE_READY;
    return err;
}

esp_err_t user_storage_check_legacy(void)
{
    uint8_t digest[DIGEST_BYTES];
    esp_err_t err = open_legacy_for_migration();
    if (err == ESP_OK) err = snapshot(legacy, false, digest);
    mbedtls_platform_zeroize(digest, sizeof(digest));
    return err;
}

esp_err_t user_storage_activate(bool reuse_existing_key)
{
    nvs_handle_t state;
    uint8_t phase;
    esp_err_t err = open_state(&state, &phase);
    if (err != ESP_OK) return err;
    user_storage_status_t status = USER_STORAGE_RECOVERY;
    if (phase == PHASE_NEW || phase == PHASE_COPY) err = activation_status(phase, &status);
    if (err == ESP_OK && status != (reuse_existing_key ? USER_STORAGE_REUSE : USER_STORAGE_ACTIVATION)) {
        err = ESP_ERR_INVALID_STATE;
    }
    if (err == ESP_OK) err = user_storage_check_legacy();
    if (err == ESP_OK) err = save_phase(state, PHASE_COPY);
    nvs_close(state);
    if (err == ESP_OK && !reuse_existing_key) err = storage_key_provision();
    return err;
}
