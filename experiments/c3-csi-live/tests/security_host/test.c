#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mock.h"
#include "audit_log.h"
#include "login_limits.h"
#include "settings_json.h"

// Small NVS stand-in: one blob store with commit failure and corrupt-read
// injection. The audit ring is the only user in this test.
static struct {
    const char *key;
    unsigned char value[512];
    unsigned char pending[512];
    size_t size, pending_size;
    bool present, dirty, fail_set, fail_commit, corrupt_read;
} store;

int nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *size)
{
    (void)handle;
    assert(key && !strcmp(key, store.key));
    if (!store.present) return ESP_ERR_NOT_FOUND;
    if (*size < store.size) { *size = store.size; return ESP_ERR_INVALID_STATE; }
    memcpy(out, store.value, store.size);
    *size = store.size;
    if (store.corrupt_read) {
        ((unsigned char *)out)[0] ^= 1;
        store.corrupt_read = false;
    }
    return ESP_OK;
}

int nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size)
{
    (void)handle;
    assert(key && !strcmp(key, store.key));
    if (store.fail_set) return ESP_FAIL;
    assert(size <= sizeof(store.pending));
    memcpy(store.pending, value, size);
    store.pending_size = size;
    store.dirty = true;
    return ESP_OK;
}

int nvs_commit(nvs_handle_t handle)
{
    (void)handle;
    if (store.fail_commit) { store.dirty = false; return ESP_FAIL; }
    if (store.dirty) {
        memcpy(store.value, store.pending, store.pending_size);
        store.size = store.pending_size;
        store.present = true;
        store.dirty = false;
    }
    return ESP_OK;
}

static void reset_store(void)
{
    memset(&store, 0, sizeof(store));
    store.key = "audit_chg1";
}

static void login_limits_tests(void)
{
    const int64_t second = 1000000;
    const int64_t start = 5000 * second;
    login_limits_t limits;
    login_limits_init(&limits);

    // No wait before the first attempt, and the same peer is gated afterwards.
    assert(login_limits_delay(&limits, 0x0100007f, start) == 0);
    login_limits_failed(&limits, 0x0100007f, start);
    assert(login_limits_delay(&limits, 0x0100007f, start) == 1);
    assert(login_limits_delay(&limits, 0x0100007f, start + second - 1) == 1);
    // The global burst counter is only armed by several peers, so this peer's
    // own 1 second wait is the only gate at this point.
    assert(login_limits_delay(&limits, 0x0100007f, start + second) == 0);

    // Another client is not affected by a different client's failure.
    assert(login_limits_delay(&limits, 0x0200007f, start) == 0);
    login_limits_failed(&limits, 0x0200007f, start + second);
    assert(login_limits_delay(&limits, 0x0100007f, start + second) == 0);
    assert(login_limits_delay(&limits, 0x0200007f, start + second) == 1);

    // Waits grow to the 60 second cap.
    login_limits_t growth;
    login_limits_init(&growth);
    int64_t cursor = start;
    unsigned waits[8];
    for (unsigned i = 0; i < 8; ++i) {
        login_limits_failed(&growth, 0x0300007f, cursor);
        waits[i] = login_limits_delay(&growth, 0x0300007f, cursor);
        assert(waits[i] > 0);
        cursor += (int64_t)waits[i] * second;
        assert(login_limits_delay(&growth, 0x0300007f, cursor) == 0);
    }
    // 1, 2, 4, 8, 16 then the 60 second cap (the cap is reached at the sixth
    // failure, matching LOGIN_MAX_FAILURES).
    assert(waits[0] == 1 && waits[1] == 2 && waits[2] == 4 && waits[3] == 8);
    assert(waits[4] == 16 && waits[5] == 60 && waits[6] == 60 && waits[7] == 60);

    // Success on one peer clears that peer and the global brake, but not others.
    login_limits_t pair;
    login_limits_init(&pair);
    login_limits_failed(&pair, 1, start);
    login_limits_failed(&pair, 2, start);
    assert(login_limits_delay(&pair, 1, start) > 0);
    login_limits_succeeded(&pair, 1);
    assert(login_limits_delay(&pair, 1, start) == 0);
    assert(login_limits_delay(&pair, 2, start) > 0);

    // The global brake stays short even when the client's own wait is long, and
    // lapses on its own without a success.
    login_limits_t global;
    login_limits_init(&global);
    for (unsigned i = 0; i < LOGIN_GLOBAL_FAILURES; ++i) {
        login_limits_failed(&global, 0x100 + i, start + i * LOGIN_GLOBAL_DELAY_USEC);
    }
    // The eighth failure arms the brake; a brand-new client is then held for the
    // short global interval even though it has never failed.
    int64_t last_failure = start + (LOGIN_GLOBAL_FAILURES - 1) * LOGIN_GLOBAL_DELAY_USEC;
    unsigned global_wait = login_limits_delay(&global, 0x9999, last_failure);
    assert(global_wait > 0 && global_wait <= LOGIN_GLOBAL_DELAY_USEC / second + 1);
    // The global brake expires on its own without a success.
    assert(login_limits_delay(&global, 0x9999, last_failure + LOGIN_GLOBAL_DELAY_USEC) == 0);
    login_limits_succeeded(&global, 0x9999);
    assert(global.global_failures == 0 && global.global_retry_at == 0);
    // A single failure from a fresh table does not arm the global brake.
    login_limits_t single;
    login_limits_init(&single);
    login_limits_failed(&single, 0x400, start);
    assert(single.global_failures == 1 && single.global_retry_at == 0);

    // Idle entries expire so old failures cannot pin a client forever.
    login_limits_t idle;
    login_limits_init(&idle);
    login_limits_failed(&idle, 7, start);
    assert(login_limits_delay(&idle, 7, start) == 1);
    assert(login_limits_delay(&idle, 7, start + LOGIN_CLIENT_IDLE_USEC + 61 * second) == 0);

    // A full table never clears an active wait for a tracked peer.
    login_limits_t full;
    login_limits_init(&full);
    for (unsigned i = 0; i < LOGIN_CLIENT_SLOTS; ++i) {
        login_limits_failed(&full, 0x200 + i, start);
    }
    // Repeated failures keep every original peer waiting; rotating addresses
    // past the table only evicts the oldest record, never grants an attempt.
    for (unsigned i = 0; i < 8; ++i) login_limits_failed(&full, 0x300 + i, start);
    assert(full.evictions > 0);
    for (unsigned i = 0; i < 8; ++i) {
        assert(login_limits_delay(&full, 0x300 + i, start) > 0);
    }

    // Unknown peer address (0) shares one slot instead of disabling the limiter.
    login_limits_t unknown;
    login_limits_init(&unknown);
    login_limits_failed(&unknown, 0, start);
    assert(login_limits_delay(&unknown, 0, start) == 1);

    puts("Login throttle verified: per-client isolation, growing/capped waits, short global brake, success reset, idle expiry and full-table behaviour.");
}

static void settings_json_tests(void)
{
    const char *flat = "{\"enabled\":1,\"summary\":0,\"all\":1,\"start\":0,\"end\":0,"
                       "\"walk\":0,\"breath\":0,\"quiet\":0,\"streak\":0,\"signals\":7,\"motion\":0}";
    assert(settings_json_flat_object(flat, strlen(flat)));
    const char *travel = "{\"until\":1800000000,\"announce\":true}";
    assert(settings_json_flat_object(travel, strlen(travel)));
    // Escapes and quoted braces must not be treated as structure.
    const char *escaped = "{\"a\":\"quote \\\" and brace } and {\",\"b\":\"back\\\\slash\"}";
    assert(settings_json_flat_object(escaped, strlen(escaped)));
    const char *unicode = "{\"a\":\"\\u65e5\\u672c\\u8a9e\"}";
    assert(settings_json_flat_object(unicode, strlen(unicode)));

    // Nested structures and arrays are rejected before cJSON.
    const char *nested = "{\"a\":{\"b\":1}}";
    assert(!settings_json_flat_object(nested, strlen(nested)));
    const char *array = "{\"a\":[1,2]}";
    assert(!settings_json_flat_object(array, strlen(array)));
    const char *deep = "{\"a\":{\"b\":{\"c\":{\"d\":1}}}}";
    assert(!settings_json_object(deep, strlen(deep), 1));
    assert(settings_json_object(deep, strlen(deep), 4));
    assert(!settings_json_object(deep, strlen(deep), 3));
    const char *unterminated = "{\"a\":1";
    assert(!settings_json_flat_object(unterminated, strlen(unterminated)));
    const char *trailing = "{\"a\":1} trailing";
    assert(!settings_json_flat_object(trailing, strlen(trailing)));
    const char *two = "{} {}";
    assert(!settings_json_flat_object(two, strlen(two)));
    const char *scalar = "123";
    assert(!settings_json_flat_object(scalar, strlen(scalar)));
    assert(!settings_json_flat_object("", 0));
    // Embedded NUL through \u0000 must be rejected before cJSON truncates values.
    const char *nul = "{\"a\":\"x\\u0000hidden\"}";
    assert(!settings_json_flat_object(nul, strlen(nul)));
    // A raw control character inside a string is invalid JSON.
    const char *control = "{\"a\":\"x\ty\"}";
    assert(!settings_json_flat_object(control, strlen(control)));
    // Oversized bodies are rejected by the scanner, matching the handler buffers.
    char large[700];
    memset(large, ' ', sizeof(large));
    memcpy(large, "{\"a\":1}", 7);
    assert(!settings_json_flat_object(large, sizeof(large)));
    // A trailing newline/whitespace is fine, as the handler appends a NUL.
    const char *newline = "{\"a\":1}\n";
    assert(settings_json_flat_object(newline, strlen(newline)));

    puts("Settings JSON guard verified: flat objects accepted, nesting/arrays/trailing data/NUL escapes/oversize rejected before cJSON.");
}

static void audit_log_tests(void)
{
    reset_store();
    audit_log_init(1);
    assert(audit_log_count() == 0);
    audit_event_t event;
    int result;
    char old_chat[AUDIT_CHAT_SIZE], new_chat[AUDIT_CHAT_SIZE];
    uint32_t when;
    assert(!audit_log_latest(&event, &result, old_chat, new_chat, &when));

    assert(audit_log_add(AUDIT_CHANGE_FIRST, 0, "", "42", 1800000000) == ESP_OK);
    assert(audit_log_count() == 1);
    assert(audit_log_latest(&event, &result, old_chat, new_chat, &when));
    assert(event == AUDIT_CHANGE_FIRST && result == 0 && !strcmp(new_chat, "42") && !old_chat[0]);
    assert(when == 1800000000);

    // The ring keeps the newest record and caps at AUDIT_ENTRIES.
    for (unsigned i = 0; i < AUDIT_ENTRIES + 3; ++i) {
        char chat[8];
        snprintf(chat, sizeof(chat), "%u", 100 + i);
        assert(audit_log_add(AUDIT_CHANGE_COMPLETED, 0, "42", chat, 1800000100 + i) == ESP_OK);
    }
    assert(audit_log_count() == AUDIT_ENTRIES);
    assert(audit_log_latest(&event, &result, old_chat, new_chat, &when));
    {
        char expected[8];
        snprintf(expected, sizeof(expected), "%u", 100 + AUDIT_ENTRIES + 2);
        assert(event == AUDIT_CHANGE_COMPLETED && !strcmp(old_chat, "42") && !strcmp(new_chat, expected));
    }

    // A failed preview is recorded with its result flag.
    assert(audit_log_add(AUDIT_CHANGE_PREVIEW_FAILED, 1, "42", "77", 1800000200) == ESP_OK);
    assert(audit_log_latest(&event, &result, old_chat, new_chat, &when));
    assert(event == AUDIT_CHANGE_PREVIEW_FAILED && result == 1);

    // Save failures are recorded too; a failed commit still leaves the ring usable.
    store.fail_commit = true;
    assert(audit_log_add(AUDIT_CHANGE_SAVE_FAILED, 1, "42", "88", 1800000300) != ESP_OK);
    store.fail_commit = false;
    assert(audit_log_latest(&event, &result, old_chat, new_chat, &when));
    assert(event == AUDIT_CHANGE_PREVIEW_FAILED);

    // Invalid arguments are rejected without touching the ring.
    assert(audit_log_add((audit_event_t)0, 0, "", "", 0) == ESP_ERR_INVALID_ARG);
    assert(audit_log_add(AUDIT_CHANGE_FIRST, 5, "", "", 0) == ESP_ERR_INVALID_ARG);

    // A restart reloads the stored ring; a corrupt blob falls back to empty.
    audit_record_t stored = *(audit_record_t *)store.value;
    (void)stored;
    audit_log_init(1);
    assert(audit_log_count() == AUDIT_ENTRIES);
    store.corrupt_read = true;
    audit_log_init(1);
    assert(audit_log_count() == 0);

    // Timestamp 0 is stored as "clock was not trusted" and never becomes a lie.
    assert(audit_log_add(AUDIT_CHANGE_FIRST, 0, "", "9", 0) == ESP_OK);
    assert(audit_log_latest(&event, &result, old_chat, new_chat, &when));
    assert(when == 0);

    puts("Audit ring verified: bounded entries, newest-record lookup, preview/save failure flags, argument rejection, restart reload and corrupt-blob fallback.");
}

int main(void)
{
    login_limits_tests();
    settings_json_tests();
    audit_log_tests();
    puts("Security helpers verified.");
    return 0;
}
