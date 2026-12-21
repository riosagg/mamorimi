/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "notification_monitor.h"
#include "settings_json.h"
#include "cJSON.h"
#include <string.h>

esp_err_t notification_travel_parse_save(const char *body, size_t length)
{
    if (!length || memchr(body, 0, length) || !settings_json_flat_object(body, length))
        return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_ParseWithLengthOpts(body, length + 1, NULL, true);
    const cJSON *until = cJSON_GetObjectItemCaseSensitive(root, "until");
    const cJSON *announce = cJSON_GetObjectItemCaseSensitive(root, "announce");
    const cJSON *rev = cJSON_GetObjectItemCaseSensitive(root, "rev");
    bool valid = cJSON_IsObject(root) && cJSON_GetArraySize(root) == 3 && cJSON_IsBool(announce)
        && cJSON_IsNumber(until) && until->valuedouble >= 0 && until->valuedouble <= UINT32_MAX
        && (uint32_t)until->valuedouble == until->valuedouble
        && cJSON_IsNumber(rev) && rev->valuedouble >= 1 && rev->valuedouble <= UINT32_MAX
        && (uint32_t)rev->valuedouble == rev->valuedouble;
    uint32_t deadline = valid ? (uint32_t)until->valuedouble : 0;
    uint32_t revision = valid ? (uint32_t)rev->valuedouble : 0;
    bool notify = cJSON_IsTrue(announce);
    cJSON_Delete(root);
    return valid ? notification_travel_update(deadline, notify, revision) : ESP_ERR_INVALID_ARG;
}

// Keep the dashboard request flat. Check ranges before narrowing to NVS field widths.
esp_err_t notification_plan_parse_save(const char *body, size_t length)
{
    if (!length || memchr(body, 0, length) || !settings_json_flat_object(body, length))
        return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_ParseWithLengthOpts(body, length + 1, NULL, true);
    notification_plan_t p = {0};
    uint32_t rev = 0, confirm = 0;
    bool valid = cJSON_IsObject(root);
    unsigned expected = 0;
#define FIELD(key, target, limit) do { \
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key); \
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= 0 && item->valuedouble <= (limit)) || \
        (uint32_t)item->valuedouble != item->valuedouble) valid = false; \
    else (target) = (uint32_t)item->valuedouble; \
    ++expected; \
} while (0)
#define SCHEDULE(key, s) do { \
    FIELD(key, s.enabled, 1); FIELD(key "Mask", s.signals, DETECT_ALL); \
    FIELD(key "Start", s.start, 1439); FIELD(key "End", s.end, 1439); \
    FIELD(key "From", s.exclude_start, 1439); FIELD(key "To", s.exclude_end, 1439); \
} while (0)
    FIELD("v", p.version, NOTIFY_PLAN_VERSION);
    FIELD("rev", rev, UINT32_MAX);
    FIELD("confirm", confirm, 1);
    SCHEDULE("hit", p.hit);
    FIELD("repeat", p.repeat_minutes, MAX_REPEAT_MINUTES);
    SCHEDULE("idle", p.idle);
    FIELD("walk", p.walk, UINT16_MAX);
    FIELD("motion", p.motion, UINT16_MAX);
    FIELD("breath", p.breath, UINT16_MAX);
    FIELD("streak", p.minutes, MAX_STREAK_MINUTES);
    FIELD("summary", p.summary, 1);
    FIELD("sumStart", p.summary_start, 1439);
    FIELD("sumEnd", p.summary_end, 1439);
#undef SCHEDULE
#undef FIELD
    valid = valid && rev && (unsigned)cJSON_GetArraySize(root) == expected;
    cJSON_Delete(root);
    return valid ? notification_plan_save(&p, rev, confirm) : ESP_ERR_INVALID_ARG;
}
