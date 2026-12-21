/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "telegram_remote.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "esp_random.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/sha256.h"
#include "notification_monitor.h"
#include "telegram_settings.h"
#include "threshold_settings.h"
#include "telegram_display.h"

enum { OPERATOR_MAX = 4, SESSION_SECONDS = 300 };
enum screen { CLOSED, MENU, RULES, HIT, IDLE, REPORT, LIMITS, TRAVEL, INPUT, CONFIRM };
enum rule_page { RULE_MAIN, RULE_SIGNALS, RULE_SCHEDULE, RULE_PAUSE, RULE_DURATION, RULE_REPEAT };
enum field {
    NO_FIELD,
    WALK_COUNT,
    BREATH_COUNT,
    MOTION_COUNT,
    EXCLUSION,
    STREAK_TIME,
    HOURS,
    WALK_LIMIT,
    BREATH_LIMIT,
    MOTION_LIMIT,
    RETURN_DATE,
    REPEAT_TIME
};
typedef struct {
    uint8_t binding[16];
    uint32_t enabled, count;
    int64_t users[OPERATOR_MAX];
} remote_policy_t;
typedef struct {
    char nonce[33];
    int64_t user, expires, message, prompt, origin;
    uint64_t log_grant;
    enum screen screen, target, edit;
    enum field field;
    enum rule_page page;
    bool awaiting_end;
    uint16_t start_time;
    notification_snapshot_t snapshot;
    bool converted;
    thresholds_t limits;
    uint32_t threshold_revision, until;
    bool announce, can_edit;
} remote_session_t;

static const char *TAG = "telegram_remote";
static SemaphoreHandle_t mutex;
static nvs_handle_t storage;
static remote_policy_t policy;
static bool status_brief;
static remote_session_t session;
static int64_t candidate, candidate_expires;
static char candidate_name[80];
static const char *receive_state = "starting";
static bool reset_receiver = true;
static int64_t offset = -1;
static int64_t accept_after;
static bool entry_pending, settings_published;
static uint32_t entry_revision;
// Rendering runs only in the serialized Telegram worker. Keep reply buffers off its TLS stack.
static struct {
    char text[TG_STATUS_REPLY_SIZE];
    char detail[640];
} display;

static int64_t seconds_now(void)
{
    return esp_timer_get_time() / 1000000;
}

static bool bound(const telegram_destination_t *destination)
{
    uint8_t hash[32];
    return destination->chat[0] &&
           !mbedtls_sha256((const uint8_t *)destination, sizeof(*destination), hash, 0) &&
           !memcmp(hash, policy.binding, sizeof(policy.binding));
}

static bool authorized(int64_t user)
{
    for (unsigned i = 0; i < policy.count; ++i)
        if (policy.users[i] == user)
            return true;
    return false;
}

static int64_t user_number(const char *text)
{
    if (!text || !text[0] || strspn(text, "0123456789") != strlen(text))
        return 0;
    char *end;
    unsigned long long id = strtoull(text, &end, 10);
    return !*end && id > 0 && id <= UINT64_C(4503599627370495) ? (int64_t)id : 0;
}

// Discard the previous chat's updates, edit session and pending family request.
// The next poll publishes the controls appropriate to the confirmed destination.
static void restart_receiver(void)
{
    session = (remote_session_t){0};
    candidate = 0;
    reset_receiver = true;
    accept_after = telegram_clock_ready() ? (int64_t)time(NULL) : 0;
    receive_state = "starting";
}

void telegram_remote_destination_changed(void)
{
    if (!mutex) return;
    xSemaphoreTake(mutex, portMAX_DELAY);
    restart_receiver();
    entry_pending = true;
    ++entry_revision;
    xSemaphoreGive(mutex);
}

esp_err_t telegram_remote_prepare_pairing(const telegram_destination_t *previous, const telegram_destination_t *next)
{
    if (!memcmp(previous, next, sizeof(*next))) return ESP_OK;
    if (!mutex) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    // Returning to an old recipient starts a new pairing. Discard its dormant
    // permissions before publishing the destination, including across a reboot.
    if (bound(next)) {
        const remote_policy_t empty = {0};
        result = nvs_set_blob(storage, "tg_remote1", &empty, sizeof(empty));
        if (result == ESP_OK) result = nvs_commit(storage);
        if (result == ESP_OK) policy = empty;
    }
    xSemaphoreGive(mutex);
    return result;
}

esp_err_t telegram_remote_init(nvs_handle_t nvs)
{
    storage = nvs;
    if (!mutex) mutex = xSemaphoreCreateMutex();
    if (!mutex)
        return ESP_ERR_NO_MEM;
    uint8_t saved_view;
    size_t view_size = sizeof(saved_view);
    status_brief = true;
    if (nvs_get_blob(storage, "tg_brief1", &saved_view, &view_size) == ESP_OK &&
        view_size == sizeof(saved_view)) {
        // The preview used 2 for the layout now shown by Detail (0).
        status_brief = saved_view != 0 && saved_view != 2;
    }
    policy = (remote_policy_t){0};
    remote_policy_t saved;
    size_t size = sizeof(saved);
    if (nvs_get_blob(storage, "tg_remote1", &saved, &size) == ESP_OK && size == sizeof(saved) &&
        saved.enabled <= 1 && saved.count <= OPERATOR_MAX && (!saved.enabled || saved.count)) {
        bool valid = true;
        for (unsigned i = 0; i < saved.count; ++i)
            valid &= saved.users[i] > 0 && saved.users[i] <= INT64_C(4503599627370495);
        if (valid) policy = saved;
    }
    telegram_remote_destination_changed();
    return ESP_OK;
}

bool telegram_remote_enabled(const telegram_destination_t *destination)
{
    if (!mutex)
        return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool enabled = policy.enabled && bound(destination);
    xSemaphoreGive(mutex);
    return enabled;
}

bool telegram_remote_needs_service(const telegram_destination_t *destination)
{
    return mutex && destination->chat[0];
}

static esp_err_t save_status_display(bool brief)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    if (brief != status_brief) {
        uint8_t next = brief, previous = status_brief;
        result = nvs_set_blob(storage, "tg_brief1", &next, sizeof(next));
        if (result == ESP_OK) result = nvs_commit(storage);
        if (result == ESP_OK) status_brief = brief;
        else {
            // Restore the old preference before another operation commits this handle.
            if (nvs_set_blob(storage, "tg_brief1", &previous, sizeof(previous)) == ESP_OK)
                (void)nvs_commit(storage);
        }
    }
    xSemaphoreGive(mutex);
    return result;
}

esp_err_t telegram_remote_control(const telegram_destination_t *destination, const char *command)
{
    if (!mutex)
        return ESP_ERR_NO_MEM;
    if (!strcmp(command, "display brief")) return save_status_display(true);
    if (!strcmp(command, "display detail")) return save_status_display(false);
    if (!destination->chat[0])
        return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (!strcmp(command, "menu")) {
        entry_pending = true;
        ++entry_revision;
        xSemaphoreGive(mutex);
        return ESP_OK;
    }
    remote_policy_t next = policy;
    if (!bound(destination)) {
        next = (remote_policy_t){0};
        uint8_t hash[32];
        mbedtls_sha256((const uint8_t *)destination, sizeof(*destination), hash, 0);
        memcpy(next.binding, hash, sizeof(next.binding));
        int64_t registrar = user_number(destination->user);
        if (registrar)
            next.users[next.count++] = registrar;
    }
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (!strcmp(command, "enable")) {
        if (!next.count) {
            int64_t registrar = user_number(destination->user);
            if (registrar)
                next.users[next.count++] = registrar;
        }
        if (next.count) {
            next.enabled = 1;
            result = ESP_OK;
        }
    } else if (!strcmp(command, "disable")) {
        next.enabled = 0;
        result = ESP_OK;
    } else if (!strncmp(command, "approve ", 8)) {
        int64_t id = user_number(command + 8);
        if (next.enabled && !strcmp(destination->kind, "group") && id && id == candidate &&
            seconds_now() < candidate_expires && next.count < OPERATOR_MAX) {
            bool exists = false;
            for (unsigned i = 0; i < next.count; ++i)
                exists |= next.users[i] == id;
            if (!exists)
                next.users[next.count++] = id;
            result = ESP_OK;
        }
    } else if (!strncmp(command, "remove ", 7)) {
        int64_t id = user_number(command + 7);
        for (unsigned i = 0; i < next.count; ++i) {
            if (id && next.users[i] == id) {
                memmove(next.users + i, next.users + i + 1, (next.count - i - 1) * sizeof(next.users[0]));
                next.users[--next.count] = 0;
                if (!next.count)
                    next.enabled = 0;
                result = ESP_OK;
                break;
            }
        }
    }
    if (result == ESP_OK) {
        result = nvs_set_blob(storage, "tg_remote1", &next, sizeof(next));
        if (result == ESP_OK)
            result = nvs_commit(storage);
        if (result == ESP_OK) {
            if (!strcmp(command, "enable") || !strcmp(command, "disable") || policy.enabled != next.enabled)
                entry_pending = true;
            ++entry_revision;
            policy = next;
            ESP_LOGI(TAG, "Remote access settings saved");
            restart_receiver();
        }
    }
    xSemaphoreGive(mutex);
    return result;
}

void telegram_remote_status(const telegram_destination_t *destination, char *body, size_t size)
{
    if (!mutex) {
        snprintf(body, size, "{\"error\":\"unavailable\"}");
        return;
    }
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool matches = bound(destination);
    cJSON *root = cJSON_CreateObject(), *users = cJSON_CreateArray();
    if (!root || !users) {
        cJSON_Delete(root);
        cJSON_Delete(users);
        xSemaphoreGive(mutex);
        snprintf(body, size, "{\"error\":\"unavailable\"}");
        return;
    }
    cJSON_AddBoolToObject(root, "paired", destination->chat[0]);
    cJSON_AddBoolToObject(root, "group", !strcmp(destination->kind, "group"));
    cJSON_AddBoolToObject(root, "enabled", matches && policy.enabled);
    cJSON_AddBoolToObject(root, "statusBrief", status_brief);
    cJSON_AddStringToObject(root, "state", !telegram_clock_ready() ? "clock" : receive_state);
    if (matches) {
        for (unsigned i = 0; i < policy.count; ++i) {
            char id[24];
            snprintf(id, sizeof(id), "%" PRId64, policy.users[i]);
            cJSON_AddItemToArray(users, cJSON_CreateString(id));
        }
    } else if (destination->user[0])
        cJSON_AddItemToArray(users, cJSON_CreateString(destination->user));
    cJSON_AddItemToObject(root, "users", users);
    char id[24] = "";
    if (matches && candidate && seconds_now() < candidate_expires)
        snprintf(id, sizeof(id), "%" PRId64, candidate);
    cJSON_AddStringToObject(root, "candidate", id);
    cJSON_AddStringToObject(root, "name", id[0] ? candidate_name : "");
    bool printed = root && cJSON_PrintPreallocated(root, body, size, false);
    cJSON_Delete(root);
    xSemaphoreGive(mutex);
    if (!printed)
        snprintf(body, size, "{\"error\":\"unavailable\"}");
}

static void new_session(int64_t user, int64_t origin, bool can_edit, uint64_t log_grant)
{
    session = (remote_session_t){
        .user = user, .origin = origin, .expires = seconds_now() + SESSION_SECONDS, .screen = MENU,
        .can_edit = can_edit, .log_grant = log_grant};
    uint8_t random[16];
    esp_fill_random(random, sizeof(random));
    for (unsigned i = 0; i < sizeof(random); ++i)
        snprintf(session.nonce + i * 2, 3, "%02x", random[i]);
    if (!can_edit) return;
    notification_plan_get(&session.snapshot, &session.until, &session.announce);
    session.threshold_revision = threshold_settings_get(&session.limits);
}

static bool keyboard_button(cJSON *row, const char *label, const char *data)
{
    cJSON *item = cJSON_CreateObject();
    if (item && cJSON_AddStringToObject(item, "text", label)
        && cJSON_AddStringToObject(item, "callback_data", data) && cJSON_AddItemToArray(row, item))
        return true;
    cJSON_Delete(item);
    return false;
}

static void button(cJSON *keyboard, const remote_session_t *draft, const char *label, const char *action)
{
    char data[64];
    snprintf(data, sizeof(data), "mr:%s:%s", draft->nonce, action);
    cJSON *row = cJSON_CreateArray();
    if (!row || !keyboard_button(row, label, data) || !cJSON_AddItemToArray(keyboard, row))
        cJSON_Delete(row);
}

static void selection_button(cJSON *keyboard, const remote_session_t *draft, const char *label, bool selected,
                             const char *action)
{
    char text[64];
    snprintf(text, sizeof(text), "%s %s", selected ? "☑" : "☐", label);
    button(keyboard, draft, text, action);
}

static const unsigned presets[] = {6, 12, 24, 48, 72};
static const unsigned repeat_presets[] = {1, 5, 15, 30, 60};
_Static_assert(sizeof(presets) == sizeof(repeat_presets), "Both menus have five shortcuts");

static void duration_buttons(cJSON *keyboard, const remote_session_t *draft, telegram_language_t language)
{
    bool repeat = draft->page == RULE_REPEAT;
    if (repeat) button(keyboard, draft, telegram_text(language, TG_TEXT_ONCE), "once");
    cJSON *row = NULL;
    for (unsigned i = 0; i < sizeof(presets) / sizeof(presets[0]); ++i) {
        if (i % 3 == 0) {
            row = cJSON_CreateArray();
            if (!row || !cJSON_AddItemToArray(keyboard, row)) {
                cJSON_Delete(row);
                return;
            }
        }
        char data[64], label[32];
        unsigned n = repeat ? repeat_presets[i] : presets[i];
        snprintf(data, sizeof(data), "mr:%s:%s%u", draft->nonce, repeat ? "gap" : "duration", n);
        snprintf(label, sizeof(label), telegram_text(language, repeat ? TG_TEXT_REPEAT_PERIOD : TG_TEXT_HOUR_CHOICE), n);
        keyboard_button(row, label, data);
    }
    button(keyboard, draft, telegram_text(language, TG_TEXT_STREAK), repeat ? "repeat_time" : "streak");
}

static bool reading_old(const remote_session_t *draft)
{
    return draft->snapshot.legacy && !draft->converted;
}

static bool rule_editor(enum screen screen)
{
    return screen == HIT || screen == IDLE || screen == REPORT;
}

static bool render_rules(telegram_language_t language, const notification_snapshot_t *snapshot, bool previous)
{
    if (!previous) return telegram_plan_text(language, &snapshot->plan, display.detail, sizeof(display.detail));
    return telegram_rules_text(language, &snapshot->previous, display.detail, sizeof(display.detail)) &&
           strlcat(display.detail, telegram_text(language, TG_TEXT_LEGACY), sizeof(display.detail)) < sizeof(display.detail);
}

static void value_button(cJSON *keyboard, const remote_session_t *draft, const char *label,
                         const char *value, const char *action)
{
    char title[128];
    snprintf(title, sizeof(title), "%s · %s", label, value);
    button(keyboard, draft, title, action);
}

static void rule_buttons(cJSON *keyboard, const remote_session_t *draft, telegram_language_t language)
{
    const notification_plan_t *p = &draft->snapshot.plan;
    enum screen screen = draft->screen;
    if (reading_old(draft)) {
        button(keyboard, draft, telegram_text(language, TG_TEXT_CONVERT), "convert");
        return;
    }
    if (screen == RULES) {
        // These open editors. Only the checkboxes inside them change values.
        value_button(keyboard, draft, telegram_text(language, TG_TEXT_HIT),
                     telegram_text(language, p->hit.enabled ? TG_TEXT_ON : TG_TEXT_OFF), "hit");
        value_button(keyboard, draft, telegram_text(language, TG_TEXT_IDLE),
                     telegram_text(language, p->idle.enabled ? TG_TEXT_ON : TG_TEXT_OFF), "idle");
        value_button(keyboard, draft, telegram_text(language, TG_TEXT_REPORT),
                     telegram_text(language, p->summary ? TG_TEXT_ON : TG_TEXT_OFF), "report");
    } else {
        const notification_schedule_t *s = screen == HIT ? &p->hit : &p->idle;
        char value[64];
        switch (draft->page) {
        case RULE_MAIN:
            if (screen == REPORT) {
                button(keyboard, draft, telegram_text(language, TG_TEXT_SUMMARY_TOGGLE), "summary");
            } else {
                selection_button(keyboard, draft, telegram_text(language, screen == HIT ? TG_TEXT_HIT : TG_TEXT_IDLE),
                                 s->enabled, "enabled");
                button(keyboard, draft, telegram_text(language, screen == HIT ? TG_TEXT_TARGET_COUNTS : TG_TEXT_TARGETS), "signals");
                if (screen == HIT) {
                    telegram_repeat_text(language, value, sizeof(value), p->repeat_minutes);
                    value_button(keyboard, draft, telegram_text(language, TG_TEXT_REPEAT), value, "repeat");
                } else {
                    snprintf(value, sizeof(value), telegram_text(language, TG_TEXT_DURATION), p->minutes / 60, p->minutes % 60);
                    value_button(keyboard, draft, telegram_text(language, TG_TEXT_IDLE_TIME), value, "duration");
                }
            }
            telegram_window_text(language, value, sizeof(value), screen == REPORT ? p->summary_start : s->start,
                                 screen == REPORT ? p->summary_end : s->end);
            value_button(keyboard, draft, telegram_text(language, TG_TEXT_WHEN), value, "schedule");
            if (screen != REPORT) {
                if (s->exclude_start == s->exclude_end)
                    snprintf(value, sizeof(value), "%s", telegram_text(language, TG_TEXT_OFF));
                else telegram_window_text(language, value, sizeof(value), s->exclude_start, s->exclude_end);
                value_button(keyboard, draft, telegram_text(language, TG_TEXT_PAUSE), value, "pause");
            }
            break;
        case RULE_DURATION:
        case RULE_REPEAT:
            duration_buttons(keyboard, draft, language);
            break;
        case RULE_SCHEDULE:
            button(keyboard, draft, telegram_text(language, TG_TEXT_ALL_DAY), "allday");
            if (screen == HIT) button(keyboard, draft, telegram_text(language, TG_TEXT_MORNING), "morning");
            button(keyboard, draft, telegram_text(language, TG_TEXT_HOURS), "hours");
            break;
        case RULE_PAUSE:
            button(keyboard, draft, telegram_text(language, TG_TEXT_NO_PAUSE), "no_pause");
            button(keyboard, draft, telegram_text(language, TG_TEXT_EDIT_PAUSE), "exclude");
            break;
        case RULE_SIGNALS:
            selection_button(keyboard, draft, telegram_text(language, TG_TEXT_CROSSING), s->signals & DETECT_WALK, "select_walk");
            selection_button(keyboard, draft, telegram_text(language, TG_TEXT_MOTION), s->signals & DETECT_MOTION, "select_motion");
            selection_button(keyboard, draft, telegram_text(language, TG_TEXT_BREATHING), s->signals & DETECT_BREATH, "select_breath");
            if (screen == HIT) {
                if (s->signals & DETECT_WALK)
                    button(keyboard, draft, telegram_text(language, TG_TEXT_CROSSING_COUNT), "walk");
                if (s->signals & DETECT_MOTION)
                    button(keyboard, draft, telegram_text(language, TG_TEXT_MOTION_COUNT), "motion");
                if (s->signals & DETECT_BREATH)
                    button(keyboard, draft, telegram_text(language, TG_TEXT_BREATHING_COUNT), "breath");
            }
            break;
        }
        button(keyboard, draft, telegram_text(language, TG_TEXT_BACK), "back");
    }
    button(keyboard, draft, telegram_text(language, TG_TEXT_REVIEW), "confirm");
}

// Match the dashboard example, counting the seconds after the last activity.
// Compute the number of daily pauses directly, even for a minute of coverage per day.
static void idle_example(telegram_language_t language, const notification_plan_t *p)
{
    const notification_schedule_t *s = &p->idle;
    unsigned a = s->exclude_start, b = s->exclude_end;
    if (!s->enabled || a == b || notification_plan_check(p) != PLAN_OK) return;
    bool all_day = s->start == s->end;
    unsigned start = all_day ? 450 : s->start;
    if (a < b ? start >= a && start < b : start >= a || start < b) start = b;
    unsigned span = (b + MINUTES_PER_DAY - a) % MINUTES_PER_DAY;
    unsigned until_pause = (a + MINUTES_PER_DAY - start) % MINUTES_PER_DAY;
    unsigned pauses = p->minutes < until_pause ? 0 : 1 + (p->minutes - until_pause) / (MINUTES_PER_DAY - span);
    unsigned finish = start + p->minutes + pauses * span;
    if (!all_day && finish - start >= (s->end + MINUTES_PER_DAY - start) % MINUTES_PER_DAY) return;
    size_t used = strlen(display.text);
    snprintf(display.text + used, sizeof(display.text) - used, telegram_text(language, TG_TEXT_IDLE_EXAMPLE),
             start / 60, start % 60, finish / 60 % 24, finish % 60, finish / MINUTES_PER_DAY);
}

static const char *show_screen(const telegram_destination_t *destination, const remote_session_t *draft,
                               telegram_language_t language)
{
    cJSON *markup = cJSON_CreateObject(), *keyboard = cJSON_CreateArray();
    if (!markup || !keyboard) {
        cJSON_Delete(markup);
        cJSON_Delete(keyboard);
        return "unavailable";
    }
    enum screen screen = draft->screen == CONFIRM ? draft->target : draft->screen;
    bool rendered = true;
    if (screen == MENU && draft->log_grant)
        snprintf(display.detail, sizeof(display.detail), "%s", telegram_text(language, TG_TEXT_LOG_HINT));
    else if (rule_editor(screen))
        rendered = telegram_rule_text(language, &draft->snapshot.plan,
            screen == HIT ? NOTICE_HIT : screen == IDLE ? NOTICE_IDLE : NOTICE_SUMMARY, display.detail, sizeof(display.detail));
    else if (screen == RULES)
        rendered = render_rules(language, &draft->snapshot, reading_old(draft));
    else if (screen == LIMITS)
        snprintf(display.detail, sizeof(display.detail), telegram_text(language, TG_TEXT_LIMITS),
                 draft->limits.walk, draft->limits.motion, draft->limits.breath);
    else if (screen == TRAVEL)
        rendered = telegram_travel_text(language, draft->until, draft->announce, display.detail, sizeof(display.detail));
    else
        display.detail[0] = '\0';
    if (!rendered) {
        cJSON_Delete(markup);
        cJSON_Delete(keyboard);
        return "unavailable";
    }
    telegram_text_t heading = draft->screen == CONFIRM ? TG_TEXT_CHANGES : TG_TEXT_SETTINGS;
    if (rule_editor(screen)) {
        switch (draft->page) {
        case RULE_MAIN: heading = TG_TEXT_RULES_BUTTON; break;
        case RULE_SIGNALS: heading = screen == HIT ? TG_TEXT_TARGET_COUNTS : TG_TEXT_TARGETS; break;
        case RULE_SCHEDULE: heading = TG_TEXT_WHEN; break;
        case RULE_PAUSE: heading = TG_TEXT_PAUSE; break;
        case RULE_DURATION: heading = TG_TEXT_IDLE_TIME; break;
        case RULE_REPEAT: heading = TG_TEXT_REPEAT; break;
        }
    }
    snprintf(display.text, sizeof(display.text), "mamorimi｜%s%s%s", telegram_text(language, heading),
             rule_editor(screen) ? "" : "\n", display.detail);
    if ((screen == HIT || screen == IDLE) && (draft->page == RULE_MAIN || draft->page == RULE_REPEAT)) {
        telegram_text_t hint = screen == IDLE ? TG_TEXT_EDIT_IDLE :
            (draft->snapshot.plan.repeat_minutes || draft->page == RULE_REPEAT) ? TG_TEXT_REPEAT_HELP : TG_TEXT_EDIT_HIT;
        strlcat(display.text, telegram_text(language, hint), sizeof(display.text));
    }
    if ((screen == IDLE && draft->page == RULE_MAIN) || (draft->screen == CONFIRM && screen == RULES))
        idle_example(language, &draft->snapshot.plan);
    if (screen == RULES && draft->snapshot.legacy)
        strlcat(display.text, telegram_text(language, TG_TEXT_SWITCH), sizeof(display.text));
    if (draft->screen == CONFIRM) {
        strlcat(display.text,
                screen == RULES    ? telegram_text(language, TG_TEXT_RULES_RESET)
                : screen == TRAVEL ? telegram_text(language, TG_TEXT_INACTIVITY_RESET)
                                   : "",
                sizeof(display.text));
        button(keyboard, draft, telegram_text(language, TG_TEXT_APPLY), "apply");
        button(keyboard, draft, telegram_text(language, TG_TEXT_BACK), "back");
    } else if (screen == MENU) {
        button(keyboard, draft, telegram_text(language, TG_TEXT_CHECK_STATUS), "status");
        if (draft->can_edit) {
            button(keyboard, draft, telegram_text(language, TG_TEXT_TRAVEL_MODE), "travel");
            button(keyboard, draft, telegram_text(language, TG_TEXT_RULES_BUTTON), "rules");
            button(keyboard, draft, telegram_text(language, TG_TEXT_LIMITS_BUTTON), "limits");
        }
        if (draft->log_grant)
            button(keyboard, draft, telegram_text(language, TG_TEXT_LOG_BUTTON), "log");
    } else if (screen == RULES || rule_editor(screen)) {
        rule_buttons(keyboard, draft, language);
    } else if (screen == LIMITS) {
        button(keyboard, draft, telegram_text(language, TG_TEXT_CROSSING), "walk_limit");
        button(keyboard, draft, telegram_text(language, TG_TEXT_BREATHING), "breath_limit");
        button(keyboard, draft, telegram_text(language, TG_TEXT_MOTION), "motion_limit");
        button(keyboard, draft, telegram_text(language, TG_TEXT_REVIEW), "confirm");
    } else if (screen == TRAVEL) {
        button(keyboard, draft, telegram_text(language, TG_TEXT_RESUME_AT), "date");
        button(keyboard, draft, telegram_text(language, TG_TEXT_RESUME_NOW), "resume");
        button(keyboard, draft, telegram_text(language, TG_TEXT_ANNOUNCE), "announce");
        button(keyboard, draft, telegram_text(language, TG_TEXT_REVIEW), "confirm");
    }
    button(keyboard, draft, telegram_text(language, TG_TEXT_CANCEL), "cancel");
    cJSON_AddItemToObject(markup, "inline_keyboard", keyboard);
    char *json = cJSON_PrintUnformatted(markup);
    cJSON_Delete(markup);
    int64_t message = 0;
    const char *error =
        json ? telegram_send_message(destination, display.text, json, 0, NULL, &message) : "unavailable";
    cJSON_free(json);
    if (!error && draft->screen == MENU)
        ESP_LOGI(TAG, "Remote settings menu sent");
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (!strcmp(session.nonce, draft->nonce))
        session.message = error ? 0 : message;
    xSemaphoreGive(mutex);
    return error;
}

static bool append_status_section(void)
{
    return strlcat(display.text, "\n\n", sizeof(display.text)) < sizeof(display.text)
        && strlcat(display.text, display.detail, sizeof(display.text)) < sizeof(display.text);
}

static bool status_text(telegram_language_t language, bool brief)
{
    detection_summary_t history;
    notification_history_get(seconds_now(), &history);
    notification_snapshot_t settings;
    uint32_t until;
    bool announce;
    notification_plan_get(&settings, &until, &announce);
    if (telegram_clock_ready() && (int64_t)until <= (int64_t)time(NULL)) until = 0;
    bool printed;
    if (brief) {
        unsigned signals = settings.legacy ? notification_signals(&settings.previous) : notification_plan_signals(&settings.plan);
        int length = snprintf(display.text, sizeof(display.text), "%s",
                              telegram_brief_history_text(language, &history, signals));
        printed = length >= 0 && (size_t)length < sizeof(display.text);
    } else {
        printed = telegram_device_status(language, display.text, sizeof(display.text))
            && telegram_history_text(language, &history, display.detail, sizeof(display.detail))
            && append_status_section();
    }
    const notification_plan_t *p = &settings.plan;
    if (p->hit.exclude_start != p->hit.exclude_end || p->idle.exclude_start != p->idle.exclude_end)
        printed = printed && strlcat(display.text, telegram_text(language, TG_TEXT_HISTORY_RAW), sizeof(display.text)) < sizeof(display.text);
    printed = printed && render_rules(language, &settings, settings.legacy) && append_status_section();
    if (!brief || until)
        printed = printed && telegram_travel_text(language, until, announce, display.detail, sizeof(display.detail))
            && append_status_section();
    return printed;
}

static const char *show_status(const telegram_destination_t *destination, telegram_language_t language)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool brief = status_brief;
    xSemaphoreGive(mutex);
    return telegram_send_text(destination, status_text(language, brief) ? display.text
                             : telegram_text(language, TG_TEXT_STATUS_ERROR));
}

static const char *prompt_input(const telegram_destination_t *destination, const remote_session_t *draft,
                                telegram_language_t language)
{
    const char *text =
        telegram_text(language, TG_TEXT_PROMPT_COUNT);
    if (draft->awaiting_end) {
        snprintf(display.detail, sizeof(display.detail),
                 telegram_text(language, draft->field == HOURS ? TG_TEXT_PROMPT_END : TG_TEXT_PROMPT_PAUSE_END),
                 draft->start_time / 60, draft->start_time % 60);
        text = display.detail;
    } else if (draft->field == REPEAT_TIME)
        text = telegram_text(language, TG_TEXT_PROMPT_REPEAT);
    else if (draft->field == EXCLUSION)
        text = telegram_text(language, TG_TEXT_PROMPT_PAUSE);
    else if (draft->field == STREAK_TIME)
        text = telegram_text(language, TG_TEXT_PROMPT_STREAK);
    else if (draft->field == HOURS)
        text = telegram_text(language, TG_TEXT_PROMPT_HOURS);
    else if (draft->field == RETURN_DATE)
        text = telegram_text(language, TG_TEXT_PROMPT_DATE);
    else if (draft->field == WALK_LIMIT)
        text = telegram_text(language, TG_TEXT_PROMPT_WALK);
    else if (draft->field == MOTION_LIMIT)
        text = telegram_text(language, TG_TEXT_PROMPT_MOTION);
    else if (draft->field == BREATH_LIMIT)
        text = telegram_text(language, TG_TEXT_PROMPT_BREATH);
    int64_t prompt = 0;
    const telegram_mention_t mention = {.user = draft->user, .label = telegram_text(language, TG_TEXT_OPERATOR)};
    if (!draft->origin) {
        snprintf(display.text, sizeof(display.text), "%s\n%s", mention.label, text);
        text = display.text;
    }
    const char *error = telegram_send_message(destination, text, "{\"force_reply\":true,\"selective\":true}",
                                              draft->origin, draft->origin ? NULL : &mention, &prompt);
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (!strcmp(session.nonce, draft->nonce)) {
        session.prompt = error ? 0 : prompt;
        session.message = 0;
    }
    xSemaphoreGive(mutex);
    return error;
}

static bool input_format(const char *text, const char *format)
{
    for (size_t i = 0; format[i]; ++i) {
        if (!text[i] || (format[i] == '0' ? text[i] < '0' || text[i] > '9' : text[i] != format[i]))
            return false;
    }
    return strlen(text) == strlen(format);
}

// The caller bounds replies to 64 bytes. Normalize in place; each output
// character is at most as wide as the source, including full-width digits.
static void normalize_reply(char *text)
{
    unsigned char *p = (unsigned char *)text;
    char *out = text;
    while (*p) {
        unsigned char c = *p++;
        if (c == 0xef && p[0] == 0xbc && p[1] >= 0x90 && p[1] <= 0x9a) {
            c = '0' + p[1] - 0x90; // U+FF10..U+FF1A includes the colon.
            p += 2;
        } else if (c == 0xe3 && p[0] == 0x80 && p[1] == 0x80) {
            c = ' ';
            p += 2;
        }
        if (strchr(" \t\r\n", c)) {
            if (out != text && out[-1] != ' ') *out++ = ' ';
        } else *out++ = c;
    }
    if (out != text && out[-1] == ' ') --out;
    *out = 0;
}

static bool read_clock(const char *text, unsigned *minutes)
{
    unsigned h, m;
    if (input_format(text, "00:00") || input_format(text, "0:00")) {
        if (sscanf(text, "%u:%u", &h, &m) != 2) return false;
    } else if (input_format(text, "0000") || input_format(text, "000")) {
        unsigned hhmm = strtoul(text, NULL, 10);
        h = hhmm / 100;
        m = hhmm % 100;
    } else return false;
    if (h > 23 || m > 59) return false;
    *minutes = h * 60 + m;
    return true;
}

static bool read_duration(const char *text, unsigned limit, uint16_t *result)
{
    unsigned value;
    if (input_format(text, "00:00") || input_format(text, "0:00")) {
        unsigned h, m;
        if (sscanf(text, "%u:%u", &h, &m) != 2 || m > 59) return false;
        value = h * 60 + m;
    } else {
        size_t digits = strspn(text, "0123456789");
        if (!digits || digits > 4) return false;
        value = strtoul(text, NULL, 10);
        const char *unit = text + digits;
        if (*unit == ' ') ++unit;
        if (!strcmp(unit, "時間") || !strcmp(unit, "小时") || !strcasecmp(unit, "h")) value *= 60;
        else if (*unit && strcmp(unit, "分") && strcmp(unit, "分钟") && strcasecmp(unit, "min")) return false;
    }
    if (!value || value > limit) return false;
    *result = value;
    return true;
}

static bool return_time(const char *text, uint32_t *until)
{
    if (strlen(text) < 14 || strspn(text, "0123456789") != 4 || text[4] != '-' ||
        strspn(text+5, "0123456789") != 2 || text[7] != '-' ||
        strspn(text+8, "0123456789") != 2 || text[10] != ' ') return false;
    int year, month, day;
    unsigned minute;
    if (sscanf(text, "%d-%d-%d", &year, &month, &day) != 3 || !read_clock(text+11, &minute) ||
        year < 2024 || year > 2099 || month < 1 || month > 12)
        return false;
    static const unsigned before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    bool leap = year % 4 == 0;
    unsigned days_in_month = month == 2                                                ? 28 + leap
                             : (month == 4 || month == 6 || month == 9 || month == 11) ? 30
                                                                                       : 31;
    if (day < 1 || day > (int)days_in_month)
        return false;
    int years = year - 1970;
    int days = years * 365 + (year - 1) / 4 - 1969 / 4 - (year - 1) / 100 + 1969 / 100 + (year - 1) / 400 -
               1969 / 400 + before[month - 1] + (month > 2 && leap) + day - 1;
    *until = (uint32_t)((int64_t)days * 86400 + minute * 60 - 9 * 3600);
    return telegram_clock_ready() && *until > (int64_t)time(NULL);
}

static notification_schedule_t *current_schedule(remote_session_t *draft)
{
    return draft->edit == HIT ? &draft->snapshot.plan.hit : &draft->snapshot.plan.idle;
}

static void set_window(remote_session_t *draft, unsigned start, unsigned end)
{
    if (draft->edit == REPORT) {
        draft->snapshot.plan.summary_start = start;
        draft->snapshot.plan.summary_end = end;
    } else {
        notification_schedule_t *s = current_schedule(draft);
        s->start = start;
        s->end = end;
    }
}

static bool notification_action(remote_session_t *draft, const char *action)
{
    if (reading_old(draft)) {
        if (draft->screen == RULES && !strcmp(action, "convert")) draft->converted = true;
        return true;
    }
    if (draft->screen == RULES) {
        if (!strcmp(action, "hit")) draft->screen = draft->edit = HIT;
        else if (!strcmp(action, "idle")) draft->screen = draft->edit = IDLE;
        else if (!strcmp(action, "report")) draft->screen = draft->edit = REPORT;
        else return false;
        return true;
    }
    if (!rule_editor(draft->screen)) return false;
    notification_schedule_t *s = current_schedule(draft);
    switch (draft->page) {
    case RULE_MAIN:
        if (!strcmp(action, "schedule")) draft->page = RULE_SCHEDULE;
        else if (draft->screen == REPORT) {
            if (strcmp(action, "summary")) return false;
            draft->snapshot.plan.summary ^= 1;
        } else if (!strcmp(action, "enabled")) s->enabled ^= 1;
        else if (!strcmp(action, "signals")) draft->page = RULE_SIGNALS;
        else if (!strcmp(action, "pause")) draft->page = RULE_PAUSE;
        else if (draft->screen == HIT && !strcmp(action, "repeat")) draft->page = RULE_REPEAT;
        else if (draft->screen == IDLE && !strcmp(action, "duration")) draft->page = RULE_DURATION;
        else return false;
        return true;
    case RULE_SIGNALS:
        if (!strcmp(action, "select_walk")) s->signals ^= DETECT_WALK;
        else if (!strcmp(action, "select_motion")) s->signals ^= DETECT_MOTION;
        else if (!strcmp(action, "select_breath")) s->signals ^= DETECT_BREATH;
        else return false;
        return true;
    case RULE_SCHEDULE:
        if (!strcmp(action, "allday")) set_window(draft, 0, 0);
        else if (draft->screen == HIT && !strcmp(action, "morning")) set_window(draft, 360, 720);
        else return false;
        break;
    case RULE_PAUSE:
        if (strcmp(action, "no_pause")) return false;
        s->exclude_start = s->exclude_end = 0;
        break;
    case RULE_REPEAT:
    case RULE_DURATION: {
        bool repeat = draft->page == RULE_REPEAT;
        unsigned value = 0;
        for (unsigned i = 0; i < sizeof(presets)/sizeof(presets[0]); ++i) {
            unsigned n = repeat ? repeat_presets[i] : presets[i];
            char key[16];
            snprintf(key, sizeof(key), "%s%u", repeat ? "gap" : "duration", n);
            if (!strcmp(action, key)) value = n;
        }
        if (!value && (!repeat || strcmp(action, "once"))) return false;
        if (repeat) draft->snapshot.plan.repeat_minutes = value;
        else draft->snapshot.plan.minutes = value * 60;
        break;
    }
    }
    draft->page = RULE_MAIN;
    return true;
}

static bool apply_input(remote_session_t *draft, char *text)
{
    normalize_reply(text);
    if (draft->field == RETURN_DATE)
        return return_time(text, &draft->until);
    if (draft->field == HOURS || draft->field == EXCLUSION) {
        unsigned start = draft->start_time, end;
        char *second = strchr(text, ' ');
        if (second) {
            // Retain one-message pairs as well as the two guided replies.
            *second++ = 0;
            if (!read_clock(text, &start) || !read_clock(second, &end)) return false;
        } else if (draft->awaiting_end) {
            if (!read_clock(text, &end)) return false;
        } else {
            if (!read_clock(text, &start)) return false;
            draft->start_time = start;
            draft->awaiting_end = true;
            return true;
        }
        if (start == end && start) return false;
        draft->awaiting_end = false;
        if (draft->field == HOURS) set_window(draft, start, end);
        else {
            notification_schedule_t *s = current_schedule(draft);
            s->exclude_start = start;
            s->exclude_end = end;
        }
        return true;
    }
    if (draft->field == STREAK_TIME)
        return read_duration(text, MAX_STREAK_MINUTES, &draft->snapshot.plan.minutes);
    if (draft->field == REPEAT_TIME)
        return read_duration(text, MAX_REPEAT_MINUTES, &draft->snapshot.plan.repeat_minutes);
    if (!text[0] || strlen(text) > 7 || strspn(text, "0123456789") != strlen(text))
        return false;
    unsigned value = strtoul(text, NULL, 10);
    if (!value || value > 10000) return false;
    switch (draft->field) {
    case WALK_COUNT:
        draft->snapshot.plan.walk = value;
        break;
    case BREATH_COUNT:
        draft->snapshot.plan.breath = value;
        break;
    case MOTION_COUNT:
        draft->snapshot.plan.motion = value;
        break;
    case WALK_LIMIT:
        if (!value || value > WALK_LIMIT_MAX)
            return false;
        draft->limits.walk = value;
        break;
    case MOTION_LIMIT:
        if (!value || value > MOTION_LIMIT_MAX) return false;
        draft->limits.motion = value;
        break;
    case BREATH_LIMIT:
        if (!value || value > BREATH_LIMIT_MAX)
            return false;
        draft->limits.breath = value;
        break;
    default:
        return false;
    }
    return true;
}

static bool command_is(const char *text, const char *command, const char *bot)
{
    size_t length = strlen(command);
    return !strncasecmp(text, command, length) &&
           (!text[length] || (text[length] == '@' && !strcasecmp(text + length + 1, bot)));
}

// Parse a complete command token (including an optional @bot), not a prefix.
// Return -1 for other commands and 0 for an invalid duration.
static int log_hours(const char *text, const char *bot)
{
    if (!text || strncasecmp(text, "/log", 4)) return -1;
    size_t n = strcspn(text, " \t\r\n");
    char command[sizeof("/log@") + TG_BOT_SIZE];
    if (n >= sizeof(command)) return -1;
    memcpy(command, text, n);
    command[n] = '\0';
    if (!command_is(command, "/log", bot)) return -1;
    const char *arg = text + n;
    arg += strspn(arg, " \t\r\n");
    if (!*arg) return 12;
    if (*arg == '0' || strlen(arg) > 2 || strspn(arg, "0123456789") != strlen(arg)) return 0;
    int hours = atoi(arg);
    return hours <= 12 ? hours : 0;
}

static void acknowledge(const telegram_destination_t *destination, const cJSON *callback)
{
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(callback, "id"));
    if (!id || strlen(id) > 128)
        return;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "callback_query_id", id);
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    cJSON *result = NULL;
    if (body)
        telegram_call(destination->token, "answerCallbackQuery", body, &result);
    cJSON_free(body);
    cJSON_Delete(result);
}

static const char *handle_update(const telegram_destination_t *destination, const cJSON *update)
{
    const cJSON *callback = cJSON_GetObjectItemCaseSensitive(update, "callback_query");
    const cJSON *message = cJSON_GetObjectItemCaseSensitive(callback ? callback : update, "message");
    const cJSON *from = cJSON_GetObjectItemCaseSensitive(callback ? callback : message, "from");
    const cJSON *chat = cJSON_GetObjectItemCaseSensitive(message, "chat");
    int64_t user = telegram_id(from, "id"), chat_id = telegram_id(chat, "id");
    char chat_text[24];
    snprintf(chat_text, sizeof(chat_text), "%" PRId64, chat_id);
    if (strcmp(chat_text, destination->chat)) {
        ESP_LOGI(TAG, "Remote update ignored: different chat");
        return NULL;
    }
    if (user <= 0 || !chat_id || !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(from, "is_bot")) ||
        (!callback && cJSON_GetObjectItemCaseSensitive(message, "sender_chat")))
        return NULL;
    if (!callback) {
        int64_t date = telegram_id(message, "date"), now = (int64_t)time(NULL);
        if (date < now - SESSION_SECONDS || date > now + 60) {
            ESP_LOGI(TAG, "Remote update ignored: message time");
            return NULL;
        }
    }
    char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "text"));
    if (text) {
        size_t leading = strspn(text, " \t\r\n");
        memmove(text, text + leading, strlen(text + leading) + 1);
        size_t length = strlen(text);
        while (length && strchr(" \t\r\n", text[length - 1]))
            text[--length] = '\0';
    }
    const char *data = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(callback, "data"));
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(chat, "type"));
    bool owner = user == chat_id && user == user_number(destination->user) &&
                 !strcmp(destination->kind, "private") && type && !strcmp(type, "private") &&
                 !cJSON_GetObjectItemCaseSensitive(message, "forward_origin") &&
                 !cJSON_GetObjectItemCaseSensitive(message, "via_bot");
    uint64_t log_grant = owner ? telegram_log_grant(destination) : 0;
    bool download = false;
    telegram_language_t language = telegram_settings_language();
    const char *reply = NULL;
    bool show_state = false;
    remote_session_t draft = {0};
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool matches = bound(destination);
    // Before an operator list exists, only the person who paired this chat can ask.
    // Once saved, the list also honors users explicitly removed on the dashboard.
    bool permitted = matches ? authorized(user) : user == user_number(destination->user);
    int hours = callback ? -1 : log_hours(text, destination->bot);
    if (hours >= 0) {
        xSemaphoreGive(mutex);
        if (!permitted || !owner) return NULL;
        if (!hours) return telegram_send_text(destination, telegram_text(language, TG_TEXT_LOG_USAGE));
        return telegram_send_log(destination, language, (unsigned)hours, telegram_id(message, "date"), log_grant);
    }
    bool status_request = callback ? data && !strcmp(data, "home:status")
                                   : text && command_is(text, "/status", destination->bot);
    if (status_request) {
        xSemaphoreGive(mutex);
        if (!permitted) return NULL;
        if (callback) acknowledge(destination, callback);
        return show_status(destination, language);
    }
    bool can_edit = matches && policy.enabled;
    // A previously sent log button can outlive the dashboard grant.
    bool old_menu = owner && data && session.log_grant && !strncmp(data, "mr:", 3);
    if (!can_edit && !log_grant && !old_menu) {
        xSemaphoreGive(mutex);
        return NULL;
    }
    if (!permitted) {
        ESP_LOGI(TAG, "Remote update ignored: operator not permitted");
        if (!strcmp(destination->kind, "group") && !callback && text && command_is(text, "/request", destination->bot)) {
            if (!candidate || candidate == user || seconds_now() >= candidate_expires) {
                candidate = user;
                candidate_expires = seconds_now() + SESSION_SECONDS;
                const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(from, "first_name"));
                snprintf(candidate_name, sizeof(candidate_name), "%s", name ? name : telegram_text(language, TG_TEXT_FAMILY));
                reply = telegram_text(language, TG_TEXT_APPROVAL_NEEDED);
            }
        }
        xSemaphoreGive(mutex);
        return reply ? telegram_send_text(destination, reply) : NULL;
    }
    if (session.screen && seconds_now() >= session.expires)
        session = (remote_session_t){0};
    bool home_settings = callback && data && !strcmp(data, "home:settings");
    if (home_settings || (!callback && text &&
                                 (command_is(text, "/settings", destination->bot) ||
                                  command_is(text, "/start", destination->bot)))) {
        ESP_LOGI(TAG, "Remote settings menu requested");
        if (session.screen && session.user != user)
            reply = telegram_text(language, TG_TEXT_REMOTE_BUSY);
        else {
            new_session(user, callback ? 0 : telegram_id(message, "message_id"), can_edit, log_grant);
            draft = session;
        }
    } else if (!callback && text && command_is(text, "/cancel", destination->bot) && session.user == user) {
        session = (remote_session_t){0};
        reply = telegram_text(language, TG_TEXT_CANCELED);
    } else if (callback && data) {
        char prefix[40];
        snprintf(prefix, sizeof(prefix), "mr:%s:", session.nonce);
        const char *action = strncmp(data, prefix, strlen(prefix)) ? NULL : data + strlen(prefix);
        if (!session.screen || !session.message || session.user != user || !action ||
            session.message != telegram_id(message, "message_id"))
            reply = telegram_text(language, TG_TEXT_EXPIRED);
        else if (!strcmp(action, "log")) {
            if (!log_grant)
                reply = telegram_text(language, TG_TEXT_LOG_DISABLED);
            else if (session.screen != MENU || session.log_grant != log_grant)
                reply = telegram_text(language, TG_TEXT_EXPIRED);
            else
                download = true;
        } else if ((!can_edit || !session.can_edit) &&
                   strcmp(action, "cancel") && strcmp(action, "status")) {
            // A read-only settings menu cannot be used to submit edit callbacks.
            reply = telegram_text(language, TG_TEXT_EXPIRED);
        } else {
            session.expires = seconds_now() + SESSION_SECONDS;
            if (!strcmp(action, "cancel")) {
                session = (remote_session_t){0};
                reply = telegram_text(language, TG_TEXT_CANCELED);
            } else if (!strcmp(action, "status"))
                show_state = true;
            else if (!strcmp(action, "rules") && session.screen == MENU)
                session.screen = session.target = RULES;
            else if (!strcmp(action, "limits") && session.screen == MENU)
                session.screen = session.target = LIMITS;
            else if (!strcmp(action, "travel") && session.screen == MENU)
                session.screen = session.target = TRAVEL;
            else if (!strcmp(action, "back") && (session.screen == CONFIRM || rule_editor(session.screen))) {
                if (session.screen == CONFIRM || session.page == RULE_MAIN) session.screen = session.target;
                session.page = RULE_MAIN;
            }
            else if (session.target == RULES && notification_action(&session, action)) {
                // The draft is shown below. Only a confirmed apply writes it.
            }
            else if (!strcmp(action, "announce") && session.screen == TRAVEL)
                session.announce = !session.announce;
            else if (!strcmp(action, "resume") && session.screen == TRAVEL) {
                session.until = 0;
                session.screen = CONFIRM;
            } else if (!strcmp(action, "confirm") &&
                       (session.screen == RULES || rule_editor(session.screen) ||
                        session.screen == LIMITS || session.screen == TRAVEL)) {
                notification_check_t check = session.target == RULES ? notification_plan_check(&session.snapshot.plan) : PLAN_OK;
                if (check == PLAN_OK) session.screen = CONFIRM;
                else reply = telegram_text(language, check == PLAN_TOO_LONG ? TG_TEXT_STREAK_ALL_DAY :
                                                     check == PLAN_EMPTY_WINDOW ? TG_TEXT_EMPTY_WINDOW : TG_TEXT_RULES_INVALID);
            } else if (!strcmp(action, "apply") && session.screen == CONFIRM) {
                esp_err_t result =
                    session.target == RULES
                        ? notification_plan_save(&session.snapshot.plan, session.snapshot.revision, session.converted)
                    : session.target == LIMITS
                        ? threshold_settings_save(session.limits, session.threshold_revision)
                        : notification_travel_update(session.until, session.announce,
                                                     session.snapshot.revision);
                if (result == ESP_OK) {
                    ESP_LOGI(TAG, "Telegram remote settings applied");
                    reply = telegram_text(language, TG_TEXT_APPLIED);
                    session = (remote_session_t){0};
                } else if (result == ESP_ERR_INVALID_STATE) {
                    reply =
                        telegram_text(language, TG_TEXT_REOPEN);
                    session = (remote_session_t){0};
                } else
                    reply =
                        telegram_text(language, TG_TEXT_SAVE_ERROR);
            } else {
                static const char *const fields[] = {"", "walk", "breath", "motion", "exclude", "streak", "hours",
                                                     "walk_limit", "breath_limit", "motion_limit", "date", "repeat_time"};
                for (unsigned i = 1; i < sizeof(fields) / sizeof(fields[0]); ++i) {
                    bool correct_screen = i <= MOTION_COUNT ? session.screen == HIT && session.page == RULE_SIGNALS
                                        : i == EXCLUSION ? rule_editor(session.screen) && session.page == RULE_PAUSE
                                        : i == STREAK_TIME ? session.screen == IDLE && session.page == RULE_DURATION
                                        : i == HOURS ? rule_editor(session.screen) && session.page == RULE_SCHEDULE
                                        : i == REPEAT_TIME ? session.screen == HIT && session.page == RULE_REPEAT
                                        : i <= MOTION_LIMIT ? session.screen == LIMITS : session.screen == TRAVEL;
                    if (correct_screen && !strcmp(action, fields[i])) {
                        session.field = i;
                        session.awaiting_end = false;
                        session.screen = INPUT;
                        session.prompt = 0;
                        break;
                    }
                }
            }
            if (session.screen) {
                draft = session;
                if (draft.log_grant != log_grant) draft.log_grant = 0;
            }
        }
    } else if (can_edit && session.can_edit && !callback && text && strlen(text) <= 64 &&
               session.screen == INPUT && session.user == user &&
               session.prompt &&
               telegram_id(cJSON_GetObjectItemCaseSensitive(message, "reply_to_message"), "message_id") ==
                   session.prompt) {
        if (apply_input(&session, text)) {
            if (!session.awaiting_end) {
                session.screen = session.target == RULES ? session.edit : session.target;
                if (session.page != RULE_SIGNALS) session.page = RULE_MAIN;
            }
            session.expires = seconds_now() + SESSION_SECONDS;
        } else
            reply = telegram_text(language, TG_TEXT_INPUT_ERROR);
        draft = session;
    }
    if (!callback && text && text[0] == '/' && !reply && !show_state && !draft.screen) {
        ESP_LOGI(TAG, "Remote update ignored: unsupported command");
        if (!strchr(text, '@'))
            reply = telegram_text(language, TG_TEXT_COMMAND_HELP);
    }
    xSemaphoreGive(mutex);
    if (callback)
        acknowledge(destination, callback);
    const char *error = reply ? telegram_send_text(destination, reply) : NULL;
    if (error)
        return error;
    if (download)
        return telegram_send_log(destination, language, 12, time(NULL), log_grant);
    if (show_state)
        return show_status(destination, language);
    if (draft.screen)
        return draft.screen == INPUT ? prompt_input(destination, &draft, language) : show_screen(destination, &draft, language);
    return NULL;
}

static bool add_command(cJSON *commands, const char *name, const char *description)
{
    cJSON *item = cJSON_CreateObject();
    if (item && cJSON_AddStringToObject(item, "command", name) &&
        cJSON_AddStringToObject(item, "description", description) && cJSON_AddItemToArray(commands, item))
        return true;
    cJSON_Delete(item);
    return false;
}

static const char *send_entry(const telegram_destination_t *destination, bool can_open_settings, bool post_buttons)
{
    telegram_language_t language = telegram_settings_language();
    char body[640];
    cJSON *parameters = cJSON_CreateObject();
    cJSON *scope = cJSON_AddObjectToObject(parameters, "scope");
    bool formatted = scope && cJSON_AddStringToObject(scope, "type", "chat")
        && cJSON_AddRawToObject(scope, "chat_id", destination->chat);
    cJSON *commands = cJSON_AddArrayToObject(parameters, "commands");
    formatted = formatted && commands && add_command(commands, "status", telegram_text(language, TG_TEXT_CHECK_STATUS))
        && (!can_open_settings || add_command(commands, "settings", telegram_text(language, TG_TEXT_SETTINGS)));
    formatted = formatted && cJSON_PrintPreallocated(parameters, body, sizeof(body), false);
    cJSON_Delete(parameters);
    if (!formatted) return "unavailable";
    cJSON *result = NULL;
    const char *error = telegram_call(destination->token, "setMyCommands", body, &result);
    if (!error && !cJSON_IsTrue(result))
        error = "response";
    cJSON_Delete(result);
    if (error || !post_buttons)
        return error;
    if (!strcmp(destination->kind, "private")) {
        snprintf(body, sizeof(body), "{\"chat_id\":%s,\"menu_button\":{\"type\":\"commands\"}}",
                 destination->chat);
        result = NULL;
        error = telegram_call(destination->token, "setChatMenuButton", body, &result);
        if (!error && !cJSON_IsTrue(result))
            error = "response";
        cJSON_Delete(result);
        if (error)
            return error;
    }
    cJSON *markup = cJSON_CreateObject();
    cJSON *keyboard = cJSON_AddArrayToObject(markup, "inline_keyboard");
    cJSON *row = cJSON_CreateArray();
    formatted = keyboard && row && cJSON_AddItemToArray(keyboard, row);
    if (!formatted) cJSON_Delete(row);
    formatted = formatted && keyboard_button(row, telegram_text(language, TG_TEXT_CHECK_STATUS), "home:status")
        && (!can_open_settings || keyboard_button(row, telegram_text(language, TG_TEXT_SETTINGS), "home:settings"))
        && cJSON_PrintPreallocated(markup, body, sizeof(body), false);
    cJSON_Delete(markup);
    if (!formatted) return "unavailable";
    error = telegram_send_message(destination, telegram_text(language, can_open_settings ? TG_TEXT_CHOOSE_BUTTON : TG_TEXT_STATUS_ONLY),
                                  body, 0, NULL, NULL);
    if (!error) ESP_LOGI(TAG, "Remote entry buttons sent");
    return error;
}

// A change to log sharing alone updates the command list without posting a message.
static const char *refresh_entry(const telegram_destination_t *destination)
{
    uint64_t grant = telegram_log_grant(destination);
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool matches = bound(destination);
    bool can_open = (matches && policy.enabled) ||
                    (grant && (!matches || authorized(user_number(destination->user))));
    bool pending = entry_pending;
    uint32_t publication = entry_revision;
    bool refresh = pending || (!strcmp(destination->kind, "private") && settings_published != can_open);
    xSemaphoreGive(mutex);
    if (!refresh) return NULL;

    const char *error = send_entry(destination, can_open, pending);
    if (!error) {
        xSemaphoreTake(mutex, portMAX_DELAY);
        settings_published = can_open;
        if (publication == entry_revision)
            entry_pending = false;
        xSemaphoreGive(mutex);
    }
    return error;
}

const char *telegram_remote_poll(const telegram_destination_t *destination)
{
    if (!telegram_remote_needs_service(destination)) return NULL;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool starting = reset_receiver;
    if (starting) {
        offset = -1;
        reset_receiver = false;
        if (!accept_after)
            accept_after = (int64_t)time(NULL);
    }
    int64_t cutoff = accept_after;
    xSemaphoreGive(mutex);
    const char *error = NULL;
    bool initialized = false;
    char body[160];
    snprintf(body, sizeof(body),
             "{\"offset\":%" PRId64
             ",\"limit\":1,\"timeout\":%d,\"allowed_updates\":[\"message\",\"callback_query\"]}",
             offset, TG_POLL_SECONDS);
    cJSON *updates = NULL;
    error = telegram_poll_updates(destination->token, body, &updates);
    if (error && !strcmp(error, "interrupted")) {
        // No update was acknowledged. Retry with the same offset and startup cutoff.
        xSemaphoreTake(mutex, portMAX_DELAY);
        if (starting) reset_receiver = true;
        xSemaphoreGive(mutex);
        return NULL;
    }
    if (error && !strcmp(error, "skipped") && telegram_last_update() >= offset) {
        offset = telegram_last_update() + 1;
        initialized = true;
        error = NULL;
    }
    if (!error && updates) {
        if (!cJSON_IsArray(updates))
            error = "response";
        else {
            const cJSON *update = cJSON_GetArrayItem(updates, 0);
            int64_t id = telegram_id(update, "update_id");
            if (update && (id <= 0 || (offset >= 0 && id < offset)))
                error = "response";
            else if (update) {
                initialized = true;
                // Retain new commands sent during startup and discard the earlier backlog.
                const cJSON *message = cJSON_GetObjectItemCaseSensitive(update, "message");
                if (!starting || telegram_id(message, "date") >= cutoff)
                    error = handle_update(destination, update);
                offset = id + 1;
            } else {
                initialized = true;
                if (starting)
                    offset = 0;
            }
        }
    }
    cJSON_Delete(updates);
    if (!error && !telegram_poll_interrupted())
        error = refresh_entry(destination);
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (starting && !initialized)
        reset_receiver = true;
    const char *next_state = error ? error : "ready";
    if (strcmp(receive_state, next_state))
        ESP_LOGI(TAG, "Remote receiver: %s", next_state);
    receive_state = next_state;
    xSemaphoreGive(mutex);
    return error;
}
