/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "notification_monitor.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "telegram_settings.h"
#include "telegram_display.h"

typedef struct {
    notification_counts_t counts;
    uint32_t recipient;
    union {
        uint32_t resume_at; // Travel mode.
        uint32_t interrupted_seconds;
    };
    uint8_t attempts;
    bool sending;
    int64_t deadline;
} pending_notification_t;

typedef struct {
    uint32_t until;
    uint32_t announce;
} travel_mode_t;

enum { TRAVEL_MESSAGE = NOTICE_COUNT, INTERRUPTION_MESSAGE, PENDING_COUNT };
static const char plan_key[] = "notify_cfg4";
_Static_assert(offsetof(notification_plan_t, repeat_minutes) == 34, "notify_cfg3 layout");
static notification_plan_t plan;
static bool legacy, plan_saved;
static notification_rules_t states[NOTICE_COUNT];
static uint32_t last_epoch;
static bool have_epoch, was_connected;
static uint16_t external_resets;
static int64_t interruption_day;
static struct {
    int64_t reset_tick;
    uint32_t recipient, streak;
    bool active;
} idle_pause;

static const char *TAG = "notification_monitor";
static const char settings_key[] = "notify_cfg2";
static const char travel_key[] = "travel_mode1";
static SemaphoreHandle_t mutex;
static nvs_handle_t storage;
static notification_config_t config = {.all = 1, .signals = DETECT_ALL};
static detection_history_t history;
static travel_mode_t travel;
static uint32_t revision = 1;
static int64_t travel_retry_at;
static pending_notification_t pending[PENDING_COUNT];
// Only the worker can confirm acceptance. Keep its ticket even if the
// originating settings are changed or the pending slot is replaced.
static struct {
    uint32_t ticket, recipient;
    unsigned kind;
    int64_t limited_until;
} delivery;

static void cancel_interruption(void)
{
    memset(&idle_pause, 0, sizeof(idle_pause));
    pending[INTERRUPTION_MESSAGE].deadline = 0;
}

static void clear_idle(unsigned reason)
{
    if (states[NOTICE_IDLE].counts.streak) external_resets |= reason;
    states[NOTICE_IDLE] = (notification_rules_t){0};
    pending[NOTICE_IDLE].deadline = 0;
    cancel_interruption();
}

void notification_monitor_init(nvs_handle_t nvs)
{
    storage = nvs;
    if (!mutex) mutex = xSemaphoreCreateMutex();
    if (!mutex) {
        ESP_LOGE(TAG, "Notification settings unavailable");
        return;
    }
    config = (notification_config_t){.all = 1, .signals = DETECT_ALL};
    memset(states, 0, sizeof(states));
    memset(&history, 0, sizeof(history));
    have_epoch = was_connected = false;
    external_resets = 0;
    interruption_day = -1;
    cancel_interruption();
    travel = (travel_mode_t){0};
    memset(pending, 0, sizeof(pending));
    memset(&delivery, 0, sizeof(delivery));
    travel_retry_at = 0;
    revision = 1;
    legacy = plan_saved = false;
    plan = notification_plan_default();
    notification_plan_t loaded = {0};
    size_t size = sizeof(loaded);
    esp_err_t found = nvs_get_blob(storage, plan_key, &loaded, &size);
    if (found == ESP_ERR_NVS_NOT_FOUND) {
        // Keep v3 intact for rollback. Never enable repeated messages on upgrade.
        size = offsetof(notification_plan_t, repeat_minutes);
        found = nvs_get_blob(storage, "notify_cfg3", &loaded, &size);
        if (found == ESP_OK && size == offsetof(notification_plan_t, repeat_minutes) && loaded.version == 3) {
            loaded.version = NOTIFY_PLAN_VERSION;
            loaded.repeat_minutes = 0;
            size = sizeof(loaded);
        }
    }
    if (found == ESP_OK && size == sizeof(loaded) && notification_plan_check(&loaded) == PLAN_OK) {
        plan = loaded;
        plan_saved = true;
    } else if (found != ESP_ERR_NVS_NOT_FOUND) {
        // Never resurrect an old enabled rule when a newer record is unreadable.
        ESP_LOGW(TAG, "Unreadable notification settings, automatic alerts disabled");
    }
    notification_config_t saved;
    size = sizeof(saved);
    if (found == ESP_ERR_NVS_NOT_FOUND && nvs_get_blob(storage, settings_key, &saved, &size) == ESP_OK
        && size == sizeof(saved) && notification_config_valid(&saved)) {
        config = saved;
        legacy = notification_plan_import(&config, &plan);
    } else if (found == ESP_ERR_NVS_NOT_FOUND) {
        // The first 16 bytes retain the old layout; keep the old record for rollback.
        unsigned char old[16];
        size = sizeof(old);
        if (nvs_get_blob(storage, "notify_cfg1", old, &size) == ESP_OK && size == sizeof(old)) {
            notification_config_t migrated = {0};
            memcpy(&migrated, old, sizeof(old));
            if (notification_config_valid(&migrated)) {
                config = migrated;
                legacy = notification_plan_import(&config, &plan);
            }
        }
    }
    travel_mode_t stored;
    size = sizeof(stored);
    if (nvs_get_blob(storage, travel_key, &stored, &size) == ESP_OK
        && size == sizeof(stored) && stored.announce <= 1) {
        travel = stored;
    }
}

esp_err_t notification_monitor_save(const notification_config_t *next)
{
    return notification_monitor_update(next, 0);
}

uint32_t notification_settings_get(notification_config_t *next, uint32_t *until, bool *announce)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    *next = config;
    *until = travel.until;
    *announce = travel.announce;
    uint32_t result = revision;
    xSemaphoreGive(mutex);
    return result;
}

esp_err_t notification_monitor_update(const notification_config_t *next, uint32_t expected_revision)
{
    if (!notification_config_valid(next)) return ESP_ERR_INVALID_ARG;
    if (!mutex) return ESP_ERR_NO_MEM;

    xSemaphoreTake(mutex, portMAX_DELAY);
    if (plan_saved || (expected_revision && revision != expected_revision)) {
        xSemaphoreGive(mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (!memcmp(&config, next, sizeof(config))) {
        xSemaphoreGive(mutex);
        return ESP_OK;
    }
    esp_err_t result = nvs_set_blob(storage, settings_key, next, sizeof(*next));
    if (result == ESP_OK) result = nvs_commit(storage);
    if (result == ESP_OK) {
        config = *next;
        legacy = notification_plan_import(&config, &plan);
        ++revision;
        clear_idle(IDLE_RESET_SETTINGS);
        memset(states, 0, sizeof(states));
        for (unsigned i = 0; i < NOTICE_COUNT; ++i) pending[i].deadline = 0;
    }
    xSemaphoreGive(mutex);
    return result;
}

void notification_plan_get(notification_snapshot_t *snapshot, uint32_t *until, bool *announce)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    *snapshot = (notification_snapshot_t){.plan=plan, .legacy=legacy, .previous=config, .revision=revision};
    *until = travel.until;
    *announce = travel.announce;
    xSemaphoreGive(mutex);
}

static bool rule_changed(const notification_plan_t *next, notification_kind_t kind)
{
    notification_config_t a = notification_plan_rule(&plan, kind);
    notification_config_t b = notification_plan_rule(next, kind);
    if (memcmp(&a, &b, sizeof(a))) return true;
    if (kind == NOTICE_HIT)
        return plan.repeat_minutes != next->repeat_minutes || memcmp(&plan.hit, &next->hit, sizeof(plan.hit)) != 0;
    if (kind == NOTICE_IDLE) return memcmp(&plan.idle, &next->idle, sizeof(plan.idle)) != 0;
    return false;
}

esp_err_t notification_plan_save(const notification_plan_t *next, uint32_t expected, bool migrate)
{
    if (!mutex) return ESP_ERR_NO_MEM;
    if (notification_plan_check(next) != PLAN_OK) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    if (!expected || revision != expected || legacy != migrate) result = ESP_ERR_INVALID_STATE;
    else if (!plan_saved || memcmp(&plan, next, sizeof(plan))) {
        result = nvs_set_blob(storage, plan_key, next, sizeof(*next));
        if (result == ESP_OK) result = nvs_commit(storage);
        if (result == ESP_OK) {
            for (unsigned i = 0; i < NOTICE_COUNT; ++i) {
                if (legacy || rule_changed(next, i)) {
                    if (i == NOTICE_IDLE) {
                        clear_idle(IDLE_RESET_SETTINGS);
                        continue;
                    }
                    states[i] = (notification_rules_t){0};
                    pending[i].deadline = 0;
                }
            }
            plan = *next;
            legacy = false;
            plan_saved = true;
            ++revision;
        }
    }
    xSemaphoreGive(mutex);
    return result;
}

static esp_err_t store_travel(travel_mode_t next)
{
    esp_err_t result = nvs_set_blob(storage, travel_key, &next, sizeof(next));
    if (result == ESP_OK) result = nvs_commit(storage);
    if (result == ESP_OK) { travel = next; ++revision; }
    return result;
}

static void queue_travel_notice(uint32_t until, int64_t monotonic_seconds)
{
    const uint32_t recipient = telegram_destination_revision();
    if (recipient) {
        pending[TRAVEL_MESSAGE] = (pending_notification_t){
            .recipient = recipient, .resume_at = until, .deadline = monotonic_seconds + 600,
        };
    }
}

esp_err_t notification_travel_update(uint32_t until, bool announce, uint32_t expected_revision)
{
    if (!mutex) return ESP_ERR_NO_MEM;
    if (until && !telegram_clock_ready()) return ESP_ERR_INVALID_STATE;
    if (until && (int64_t)until <= (int64_t)time(NULL)) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(mutex, portMAX_DELAY);
    if (!expected_revision || revision != expected_revision) {
        xSemaphoreGive(mutex);
        return ESP_ERR_INVALID_STATE;
    }
    travel_mode_t old = travel;
    travel_mode_t next = {.until = until, .announce = until && announce};
    esp_err_t result = ESP_OK;
    if (old.until != next.until || old.announce != next.announce) {
        result = store_travel(next);
        if (result == ESP_OK) {
            travel_retry_at = 0;
            clear_idle(IDLE_RESET_TRAVEL);
            for (unsigned i = 0; i < NOTICE_COUNT; ++i) {
                notification_counts_t *c = &states[i].counts;
                c->quiet = c->streak = c->quiet_valid = 0;
            }
            if (legacy && until && pending[NOTICE_HIT].deadline &&
                !notification_rules_match(&config, &pending[NOTICE_HIT].counts, true))
                pending[NOTICE_HIT].deadline = 0;
            pending[TRAVEL_MESSAGE].deadline = 0;
            if (until ? announce : old.announce) {
                queue_travel_notice(until, esp_timer_get_time() / 1000000);
            }
        }
    }
    xSemaphoreGive(mutex);
    return result;
}

static uint32_t travel_deadline(int64_t utc)
{
    // Keep the saved end time visible while the clock is waiting for synchronization.
    return (int64_t)travel.until > utc ? travel.until : 0;
}

uint32_t notification_travel_until(void)
{
    if (!mutex) return 0;
    int64_t utc = telegram_clock_ready() ? (int64_t)time(NULL) : 0;
    xSemaphoreTake(mutex, portMAX_DELAY);
    uint32_t until = travel_deadline(utc);
    xSemaphoreGive(mutex);
    return until;
}

static void last_seen(uint32_t when, char result[8])
{
    if (!when) {
        snprintf(result, 8, "—");
        return;
    }
    unsigned minute = (when - 1) / 60;
    snprintf(result, 8, "%02u:%02u", minute / 60 % 24, minute % 60);
}

static void format_message(char *body, size_t limit, const pending_notification_t *message, notification_kind_t kind)
{
    const notification_counts_t *counts = &message->counts;
    if (!legacy) {
        if (!telegram_alert_text(telegram_settings_language(), &plan, kind, counts, body, limit))
            snprintf(body, limit, "%s", telegram_text(telegram_settings_language(), TG_TEXT_STATUS_ERROR));
        return;
    }
    char walk[8], breath[8], motion[8];
    last_seen(counts->last_walk, walk);
    last_seen(counts->last_breath, breath);
    last_seen(counts->last_motion, motion);
    telegram_language_t language = telegram_settings_language();
    char signals[TG_SIGNALS_TEXT_SIZE];
    notification_config_t cfg = config;
    telegram_signals_text(language, &cfg, signals);
    telegram_text_t title = kind == NOTICE_SUMMARY ? TG_TEXT_WINDOW_SUMMARY : TG_TEXT_RULE_MATCH;
    snprintf(body, limit, telegram_text(language, TG_TEXT_AUTOMATIC_NOTICE),
             telegram_text(language, title),
             cfg.start_minute / 60U, cfg.start_minute % 60U,
             cfg.end_minute / 60U, cfg.end_minute % 60U,
             cfg.start_minute == cfg.end_minute ? telegram_text(language, TG_TEXT_WINDOW_ALL_DAY) : "",
             (unsigned long)counts->walk, walk, (unsigned long)(counts->walk_valid / 60),
             (unsigned long)counts->breath, breath, (unsigned long)(counts->breath_valid / 60),
             (unsigned long)counts->motion, motion, (unsigned long)(counts->motion_valid / 60),
             signals, (unsigned long)(counts->quiet / 60), (unsigned long)(counts->streak / 60),
             (unsigned long)(counts->quiet_valid / 60));
}

static void format_travel_notice(char *text, size_t size, uint32_t until)
{
    telegram_language_t language = telegram_settings_language();
    if (!until) {
        snprintf(text, size, "%s", telegram_text(language, TG_TEXT_TRAVEL_ENDED));
        return;
    }
    time_t local = (time_t)until + 9 * 3600;
    struct tm date;
    gmtime_r(&local, &date);
    snprintf(text, size, telegram_text(language, TG_TEXT_TRAVEL_STARTED),
             date.tm_year + 1900, date.tm_mon + 1, date.tm_mday, date.tm_hour, date.tm_min);
}

static void format_interruption(char *text, size_t size, const pending_notification_t *message)
{
    unsigned long elapsed = message->interrupted_seconds, streak = message->counts.streak;
    snprintf(text, size, telegram_text(telegram_settings_language(), TG_TEXT_INTERRUPTION),
             elapsed / 3600, elapsed / 60 % 60, elapsed % 60,
             streak / 3600, streak / 60 % 60, streak % 60);
}

// Bind both kinds of pause to the original destination. Start the normal
// send timeout once online, even if CSI has not yet recovered.
static void track_interruption(const idle_diagnostics_t *idle, int64_t tick, int64_t day)
{
    bool holding = states[NOTICE_IDLE].idle_gap.held_seconds != 0;
    if (!idle_pause.active && (holding || idle->interrupted_streak)) {
        idle_pause.active = true;
        idle_pause.recipient = telegram_destination_revision();
    }
    if (!idle_pause.active) return;
    if (idle->interrupted_streak) {
        idle_pause.streak = idle->interrupted_streak;
        idle_pause.reset_tick = tick;
    }
    if (idle_pause.streak) {
        if (idle->wifi_offline) return;
        if (idle_pause.recipient && day > interruption_day && !pending[INTERRUPTION_MESSAGE].deadline) {
            // Report only confirmed time: the 301 paused seconds (excluding
            // scheduled breaks) plus any further offline seconds before this tick.
            int64_t elapsed = IDLE_MAX_HOLD_SECONDS + 1;
            if (tick > idle_pause.reset_tick) elapsed += tick - idle_pause.reset_tick - 1;
            pending[INTERRUPTION_MESSAGE] = (pending_notification_t){
                .recipient = idle_pause.recipient, .deadline = tick + 600,
                .counts.streak = idle_pause.streak,
                .interrupted_seconds = elapsed > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed,
            };
        }
    } else if (holding) {
        return;
    }
    memset(&idle_pause, 0, sizeof(idle_pause));
}

static void collect_delivery(void)
{
    if (!delivery.ticket) return;
    telegram_receipt_t receipt = telegram_notification_receipt(delivery.ticket);
    if (receipt.state == TG_RECEIPT_PENDING) return;
    delivery.ticket = 0;
    if (receipt.state == TG_RECEIPT_ACCEPTED && delivery.kind == INTERRUPTION_MESSAGE)
        interruption_day = (receipt.accepted_utc + 9 * 3600) / SECONDS_PER_DAY;

    // HTTP 429 explicitly rejects the request. A lost reply, malformed
    // response or other ambiguous outcome could already have been delivered.
    bool limited = receipt.state == TG_RECEIPT_FAILED && receipt.error && !strcmp(receipt.error, "rate");
    if (limited) delivery.limited_until = receipt.retry_at;
    pending_notification_t *message = &pending[delivery.kind];
    if (!message->sending) return; // A newer event has replaced this slot.
    message->sending = false;
    if (!limited || message->attempts >= 3 || receipt.retry_at >= message->deadline)
        message->deadline = 0;
}

unsigned notification_history_get(int64_t second, detection_summary_t *summary)
{
    if (!mutex) {
        *summary = (detection_summary_t){0};
        return 0;
    }
    xSemaphoreTake(mutex, portMAX_DELAY);
    detection_history_read(&history, second, summary);
    unsigned signals = legacy ? notification_signals(&config) : notification_plan_signals(&plan);
    xSemaphoreGive(mutex);
    return signals;
}

idle_diagnostics_t notification_monitor_sample(const measurement_snapshot_t *sample, bool notify_ready)
{
    idle_diagnostics_t idle = {.missing = !sample->valid};
    if (!mutex) return idle;
    xSemaphoreTake(mutex, portMAX_DELAY);
    collect_delivery();
    int64_t monotonic_seconds = sample->second;
    bool connected = sample->link.connected;
    // A reconnect can finish between publications without a disconnected tick.
    bool changed = have_epoch && sample->link.epoch != last_epoch;
    bool lost = have_epoch && was_connected && (!connected || changed);
    bool restored = have_epoch && connected && (!was_connected || changed);
    was_connected = connected;
    last_epoch = sample->link.epoch;
    have_epoch = true;
    notification_observation_t obs = {
        .walk = sample->signals.walk, .breath = sample->signals.breath, .motion = sample->signals.motion,
        .phase = sample->calibrating ? OBS_CALIBRATING : !connected ? OBS_DISCONNECTED :
                 restored ? OBS_RECONNECTED : !sample->valid ? OBS_MISSING : !notify_ready || !sample->ready ? OBS_RECOVERING : OBS_READY,
    };
    detection_signals_t sent = obs.phase == OBS_READY ? sample->signals : (detection_signals_t){0};
    detection_history_record(&history, monotonic_seconds, connected, sent.walk, sent.motion, sent.breath);
    int64_t utc = telegram_clock_ready() ? (int64_t)time(NULL) : 0;
    if (utc && travel.until && !travel_deadline(utc) && monotonic_seconds >= travel_retry_at) {
        bool announce = travel.announce;
        if (store_travel((travel_mode_t){0}) == ESP_OK) {
            pending[TRAVEL_MESSAGE].deadline = 0;
            if (announce) queue_travel_notice(0, monotonic_seconds);
        } else {
            travel_retry_at = monotonic_seconds + 60;
            ESP_LOGW(TAG, "Could not persist the end of travel mode");
        }
    }
    const bool traveling = travel_deadline(utc) != 0;
    // One history, independent state and pending slots, one serialized Telegram sender.
    for (unsigned i = 0; i < (legacy ? 1 : NOTICE_COUNT); ++i) {
        notification_result_t event = legacy
            ? notification_rules_step(&states[i], &config, utc, monotonic_seconds, sent.walk, sent.breath, sent.motion, traveling)
            : notification_plan_observe(&states[i], &plan, i, utc, monotonic_seconds, obs, traveling);
        if (i == NOTICE_IDLE) {
            idle = event.idle;
            if (idle.reset_reasons || sample->calibrating) pending[NOTICE_IDLE].deadline = 0;
        }
        if (!event.match && !event.summary) continue;
        uint32_t recipient = telegram_destination_revision();
        if (!recipient) continue;
        const int64_t deadline = monotonic_seconds + 600;
        if (event.match && pending[i].deadline <= monotonic_seconds) pending[i] = (pending_notification_t){
            .counts = states[i].counts, .recipient = recipient, .deadline = deadline,
        };
        if (event.summary && pending[NOTICE_SUMMARY].deadline <= monotonic_seconds)
            pending[NOTICE_SUMMARY] = (pending_notification_t){
                .counts = event.completed, .recipient = recipient, .deadline = deadline,
            };
    }

    idle.wifi_disconnect = lost;
    idle.wifi_offline = !connected;
    idle.wifi_reconnect = restored;
    idle.reset_reasons |= external_resets;
    external_resets = 0;
    int64_t day = (utc + 9 * 3600) / SECONDS_PER_DAY;
    bool recovered = obs.phase == OBS_READY && !idle.missing;
    if (legacy || !plan.idle.enabled || traveling || sample->calibrating || !utc ||
        (idle.reset_reasons & IDLE_RESET_CLOCK)) cancel_interruption();
    else track_interruption(&idle, monotonic_seconds, day);

    for (unsigned i = 0; i < PENDING_COUNT; ++i) {
        pending_notification_t *message = &pending[i];
        if (!message->deadline || message->sending) continue;
        if (monotonic_seconds >= message->deadline) {
            ESP_LOGW(TAG, "Queued notification expired before sending");
            message->deadline = 0;
        } else if (message->recipient != telegram_destination_revision()) {
            message->deadline = 0;
        } else if (connected && !delivery.ticket) {
            if (message->recipient == delivery.recipient && monotonic_seconds < delivery.limited_until) continue;
            if (i == NOTICE_IDLE && (!recovered || states[NOTICE_IDLE].idle_gap.held_seconds)) continue;
            char text[TG_NOTIFICATION_SIZE];
            if (i == INTERRUPTION_MESSAGE) {
                format_interruption(text, sizeof(text), message);
            } else if (i == TRAVEL_MESSAGE) format_travel_notice(text, sizeof(text), message->resume_at);
            else format_message(text, sizeof(text), message, i);
            esp_err_t result = telegram_send_alert(message->recipient, text, &delivery.ticket);
            if (result == ESP_OK) {
                delivery.kind = i;
                delivery.recipient = message->recipient;
                delivery.limited_until = 0;
                message->sending = true;
                ++message->attempts;
            } else if (result != ESP_ERR_INVALID_STATE) message->deadline = 0;
        }
    }
    xSemaphoreGive(mutex);
    return idle;
}

void notification_monitor_status(char *body, size_t size)
{
    if (!mutex) {
        snprintf(body, size, "{\"error\":\"unavailable\"}");
        return;
    }
    xSemaphoreTake(mutex, portMAX_DELAY);
    notification_plan_t p = plan;
    notification_config_t old = legacy ? config : (notification_config_t){0};
    uint32_t rev = revision;
    bool needs_migration = legacy;
    notification_counts_t counts = states[NOTICE_HIT].counts;
    if (!legacy) counts.streak = states[NOTICE_IDLE].counts.streak;
    int64_t utc = telegram_clock_ready() ? (int64_t)time(NULL) : 0;
    uint32_t until = travel_deadline(utc);
    bool announce = travel.announce;
    unsigned active = states[NOTICE_HIT].active | (states[NOTICE_IDLE].active << 1);
    bool queued = false;
    for (unsigned i = 0; i < PENDING_COUNT; ++i) queued |= pending[i].deadline && !pending[i].sending;
    xSemaphoreGive(mutex);

    int n = snprintf(body, size,
        "{\"v\":%u,\"rev\":%lu,\"legacy\":%u,"
        "\"hit\":%u,\"hitMask\":%u,\"hitStart\":%u,\"hitEnd\":%u,\"hitFrom\":%u,\"hitTo\":%u,\"repeat\":%u,"
        "\"idle\":%u,\"idleMask\":%u,\"idleStart\":%u,\"idleEnd\":%u,\"idleFrom\":%u,\"idleTo\":%u,"
        "\"walk\":%u,\"motion\":%u,\"breath\":%u,\"streak\":%u,\"summary\":%u,\"sumStart\":%u,\"sumEnd\":%u,"
        "\"clock\":%s,\"paired\":%s,\"travelUntil\":%lu,\"travelAnnounce\":%s,\"delivery\":\"%s\","
        "\"enabled\":%u,\"active\":%u,\"walkNow\":%lu,\"motionNow\":%lu,\"breathNow\":%lu,"
        "\"quietNow\":%lu,\"streakNow\":%lu,\"quiet\":%u,\"all\":%u,\"oldMask\":%u,"
        "\"oldCounts\":%u,\"oldSummary\":%u,\"oldStreak\":%u}",
        p.version, (unsigned long)rev, needs_migration,
        p.hit.enabled, p.hit.signals, p.hit.start, p.hit.end, p.hit.exclude_start, p.hit.exclude_end, p.repeat_minutes,
        p.idle.enabled, p.idle.signals, p.idle.start, p.idle.end, p.idle.exclude_start, p.idle.exclude_end,
        p.walk, p.motion, p.breath, p.minutes, p.summary, p.summary_start, p.summary_end,
        telegram_clock_ready() ? "true" : "false", telegram_destination_revision() ? "true" : "false",
        (unsigned long)until, announce ? "true" : "false", queued ? "queued" : telegram_notification_result(),
        needs_migration ? old.enabled : (p.hit.enabled || p.idle.enabled || p.summary), active,
        (unsigned long)counts.walk, (unsigned long)counts.motion, (unsigned long)counts.breath,
        (unsigned long)counts.quiet, (unsigned long)counts.streak, old.quiet_minutes, old.all, notification_signals(&old),
        (old.walk_count && notification_count_selected(&old, DETECT_WALK) ? DETECT_WALK : 0) |
        (old.motion_count && notification_count_selected(&old, DETECT_MOTION) ? DETECT_MOTION : 0) |
        (old.breath_count && notification_count_selected(&old, DETECT_BREATH) ? DETECT_BREATH : 0),
        old.summary, old.streak_minutes);
    if (n < 0 || (size_t)n >= size) snprintf(body, size, "{\"error\":\"size\"}");
}
