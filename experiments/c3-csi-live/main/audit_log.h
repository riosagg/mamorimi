/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "esp_err.h"
#include "nvs.h"

// Small bounded audit trail for notification-destination changes.
//
// The entry list lives in one NVS blob and holds at most AUDIT_ENTRIES records
// in a ring, so flash writes are bounded no matter how often settings change.
// Only identifiers already visible in the dashboard status are stored: chat
// IDs, the event, the delivery result and a UTC timestamp. Bot tokens, Wi-Fi
// passwords and cookies are never passed in.

enum {
    AUDIT_ENTRIES = 6,
    AUDIT_CHAT_SIZE = 24,
};

typedef enum {
    AUDIT_CHANGE_FIRST = 1,      // First registration (no previous chat).
    AUDIT_CHANGE_PREVIEW_FAILED, // Previous chat could not be told in advance.
    AUDIT_CHANGE_COMPLETED,      // Previous chat warned and the new chat saved.
    AUDIT_CHANGE_SAVE_FAILED,    // New chat could not be persisted.
} audit_event_t;

typedef struct {
    uint32_t when; // UTC seconds, 0 when the clock was not trusted.
    uint8_t event;
    uint8_t result; // 0 ok, 1 failed.
    char old_chat[AUDIT_CHAT_SIZE];
    char new_chat[AUDIT_CHAT_SIZE];
} audit_entry_t;

typedef struct {
    uint32_t version;
    uint8_t count;
    uint8_t next;
    uint16_t reserved;
    audit_entry_t entry[AUDIT_ENTRIES];
} audit_record_t;

void audit_log_init(nvs_handle_t store);

// Append one record and verify it was committed. Returns ESP_OK when stored.
esp_err_t audit_log_add(audit_event_t event, int result, const char *old_chat,
                        const char *new_chat, time_t utc);

// Latest destination-change record, if any. Returns false when empty.
bool audit_log_latest(audit_event_t *event, int *result, char old_chat[AUDIT_CHAT_SIZE],
                      char new_chat[AUDIT_CHAT_SIZE], uint32_t *utc);

// Number of stored records (0..AUDIT_ENTRIES).
unsigned audit_log_count(void);

// Stable name for the status JSON ("first", "completed", ...).
const char *audit_event_name(audit_event_t event);
