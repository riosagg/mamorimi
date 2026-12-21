/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "audit_log.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "mbedtls/platform_util.h"

// Bounded ring of destination-change records in one NVS blob.
//
// The record deliberately stores only values that are already visible in the
// authenticated dashboard: chat IDs, an event code, a result and a UTC time.
// Bot tokens, Wi-Fi passwords and cookies are never passed to this module.

static const char *TAG = "audit_log";
static const char record_key[] = "audit_chg1";
static nvs_handle_t storage;
static audit_record_t record;
static bool ready;

static void clone_chat(char *output, const char *value)
{
    if (!value || !value[0]) {
        output[0] = '\0';
        return;
    }
    snprintf(output, AUDIT_CHAT_SIZE, "%s", value);
}

static bool text_ok(const char text[AUDIT_CHAT_SIZE])
{
    return memchr(text, '\0', AUDIT_CHAT_SIZE) != NULL;
}

static bool valid_record(const audit_record_t *value)
{
    if (value->version != 1 || value->count > AUDIT_ENTRIES || value->next >= AUDIT_ENTRIES) return false;
    for (unsigned i = 0; i < value->count; ++i) {
        const audit_entry_t *entry = &value->entry[i];
        if (entry->event < AUDIT_CHANGE_FIRST || entry->event > AUDIT_CHANGE_SAVE_FAILED) return false;
        if (entry->result > 1 || !text_ok(entry->old_chat) || !text_ok(entry->new_chat)) return false;
    }
    return true;
}

void audit_log_init(nvs_handle_t store)
{
    storage = store;
    ready = false;
    memset(&record, 0, sizeof(record));
    record.version = 1;
    size_t size = sizeof(record);
    if (nvs_get_blob(storage, record_key, &record, &size) != ESP_OK || size != sizeof(record)
        || !valid_record(&record)) {
        memset(&record, 0, sizeof(record));
        record.version = 1;
    } else {
        ready = true;
    }
}

esp_err_t audit_log_add(audit_event_t event, int result, const char *old_chat,
                        const char *new_chat, time_t utc)
{
    if (event < AUDIT_CHANGE_FIRST || event > AUDIT_CHANGE_SAVE_FAILED || result < 0 || result > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    audit_record_t next = record;
    unsigned slot = next.next;
    next.entry[slot].when = utc > 0 ? (uint32_t)utc : 0;
    next.entry[slot].event = (uint8_t)event;
    next.entry[slot].result = (uint8_t)result;
    clone_chat(next.entry[slot].old_chat, old_chat);
    clone_chat(next.entry[slot].new_chat, new_chat);
    next.next = (uint8_t)((slot + 1) % AUDIT_ENTRIES);
    if (next.count < AUDIT_ENTRIES) ++next.count;
    esp_err_t error = nvs_set_blob(storage, record_key, &next, sizeof(next));
    if (error == ESP_OK) error = nvs_commit(storage);
    if (error == ESP_OK) {
        // Verify the committed blob, as the other settings stores do.
        audit_record_t verified;
        size_t size = sizeof(verified);
        if (nvs_get_blob(storage, record_key, &verified, &size) != ESP_OK || size != sizeof(next)
            || memcmp(&verified, &next, sizeof(next))) {
            error = ESP_ERR_INVALID_STATE;
        }
        mbedtls_platform_zeroize(&verified, sizeof(verified));
    }
    if (error == ESP_OK) {
        record = next;
        ready = true;
        ESP_LOGI(TAG, "Destination change recorded (event %u, result %d, %u entries)",
                 (unsigned)event, result, (unsigned)record.count);
    } else {
        ESP_LOGW(TAG, "Destination change could not be recorded: %s", esp_err_to_name(error));
    }
    mbedtls_platform_zeroize(&next, sizeof(next));
    return error;
}

bool audit_log_latest(audit_event_t *event, int *result, char old_chat[AUDIT_CHAT_SIZE],
                      char new_chat[AUDIT_CHAT_SIZE], uint32_t *utc)
{
    if (!ready || !record.count) return false;
    const audit_entry_t *entry = &record.entry[(record.next + AUDIT_ENTRIES - 1) % AUDIT_ENTRIES];
    if (event) *event = (audit_event_t)entry->event;
    if (result) *result = entry->result;
    if (old_chat) memcpy(old_chat, entry->old_chat, AUDIT_CHAT_SIZE);
    if (new_chat) memcpy(new_chat, entry->new_chat, AUDIT_CHAT_SIZE);
    if (utc) *utc = entry->when;
    return true;
}

unsigned audit_log_count(void)
{
    return ready ? record.count : 0;
}

const char *audit_event_name(audit_event_t event)
{
    static const char *const names[] = {"", "first", "preview_failed", "completed", "save_failed"};
    if (event < AUDIT_CHANGE_FIRST || event > AUDIT_CHANGE_SAVE_FAILED) return "";
    return names[event];
}
