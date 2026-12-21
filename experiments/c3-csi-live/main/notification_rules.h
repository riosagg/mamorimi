/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { MINUTES_PER_DAY = 1440, SECONDS_PER_DAY = 86400, MAX_STREAK_MINUTES = 3 * MINUTES_PER_DAY };
typedef enum { SIGNAL_UNKNOWN, SIGNAL_QUIET, SIGNAL_DETECTED } notification_signal_t;
enum { IDLE_MAX_HOLD_SECONDS = 5 * 60 };

// RAM only. A minute can contain several different causes.
enum {
    IDLE_RESET_ACTIVITY = 1 << 0, IDLE_RESET_GAP = 1 << 1, IDLE_RESET_RECOVERY = 1 << 2,
    IDLE_RESET_WIFI = 1 << 3, IDLE_RESET_WIFI_RECOVERY = 1 << 4,
    IDLE_RESET_CLOCK = 1 << 5, IDLE_RESET_CALIBRATION = 1 << 6, IDLE_RESET_TRAVEL = 1 << 7,
    IDLE_RESET_WINDOW = 1 << 8, IDLE_RESET_SETTINGS = 1 << 9,
};

// Retain raw decisions during the notification warm-up. A confirmed reaction
// can end an idle streak then, but cannot start a new alert or add quiet time.
typedef enum { OBS_READY, OBS_MISSING, OBS_RECOVERING, OBS_DISCONNECTED, OBS_RECONNECTED, OBS_CALIBRATING } notification_phase_t;
typedef struct {
    notification_signal_t walk, breath, motion;
    notification_phase_t phase;
} notification_observation_t;

typedef struct {
    uint16_t held_seconds;
    bool wifi, disconnected, wifi_held;
} idle_gap_t;

typedef struct {
    uint32_t streak_seconds, interrupted_streak;
    uint16_t reset_reasons;
    bool missing, gap_reset;
    bool wifi_disconnect, wifi_offline, wifi_reconnect;
    uint16_t held_seconds;
} idle_diagnostics_t;
typedef enum { QUIET_WALK, QUIET_BREATH, QUIET_EITHER } notification_source_t;
enum { DETECT_WALK = 1, DETECT_MOTION = 2, DETECT_BREATH = 4, DETECT_ALL = 7, DETECT_NONE = 8 };

typedef struct {
    uint16_t start_minute, end_minute;
    uint16_t walk_count, breath_count, quiet_minutes, streak_minutes;
    uint8_t enabled, summary, all, source;
    uint16_t motion_count;
    // Zero preserves the legacy source and independent count conditions. Eight means explicit none.
    uint8_t signals, reserved;
} notification_config_t;

typedef struct {
    uint32_t walk, breath, quiet, streak, walk_valid, breath_valid, quiet_valid;
    uint32_t last_walk, last_breath; // Local seconds since midnight, plus one.
    uint32_t motion, motion_valid, last_motion;
} notification_counts_t;

typedef struct {
    int64_t window, last_time, last_tick;
    int64_t next_hit_tick; // Minimum elapsed time between matches, independent of wall-clock changes.
    notification_counts_t counts;
    bool active, fired, walk_active, breath_active, motion_active;
    bool streak_notified; // A continuous all-day streak may outlive the daily window.
    idle_gap_t idle_gap;
} notification_rules_t;

typedef struct {
    bool match, summary;
    idle_diagnostics_t idle;
    notification_counts_t completed;
} notification_result_t;

unsigned notification_streak_limit(const notification_config_t *config);
// The v3 prefix is retained for loading old settings. An equal pair means all day for the schedule, no pause for exclusions.
typedef struct {
    uint16_t start, end, exclude_start, exclude_end;
    uint8_t enabled, signals;
} notification_schedule_t;

typedef struct {
    notification_schedule_t hit, idle;
    uint16_t walk, motion, breath, minutes;
    uint16_t summary_start, summary_end;
    uint8_t summary, version;
    uint16_t repeat_minutes; // Zero keeps one hit notification per window.
} notification_plan_t;

enum { NOTIFY_PLAN_VERSION = 4, MAX_REPEAT_MINUTES = MAX_STREAK_MINUTES };
typedef enum { NOTICE_HIT, NOTICE_IDLE, NOTICE_SUMMARY, NOTICE_COUNT } notification_kind_t;
typedef enum { PLAN_OK, PLAN_BAD_VALUE, PLAN_NO_SIGNALS, PLAN_EMPTY_WINDOW, PLAN_TOO_LONG } notification_check_t;

notification_plan_t notification_plan_default(void);
bool notification_plan_import(const notification_config_t *old, notification_plan_t *plan);
notification_check_t notification_plan_check(const notification_plan_t *plan);
unsigned notification_plan_signals(const notification_plan_t *plan);
notification_config_t notification_plan_rule(const notification_plan_t *plan, notification_kind_t kind);
notification_result_t notification_plan_observe(notification_rules_t *rules, const notification_plan_t *plan,
                                                notification_kind_t kind, int64_t utc, int64_t tick,
                                                notification_observation_t observation, bool traveling);
notification_result_t notification_plan_step(notification_rules_t *rules, const notification_plan_t *plan,
                                             notification_kind_t kind, int64_t utc, int64_t tick,
                                             notification_signal_t walk, notification_signal_t breath,
                                             notification_signal_t motion, bool traveling);

bool notification_config_valid(const notification_config_t *config);
bool notification_count_selected(const notification_config_t *config, unsigned flag);
unsigned notification_signals(const notification_config_t *config);
bool notification_rules_match(const notification_config_t *config, const notification_counts_t *counts,
                              bool pause_inactivity);
notification_result_t notification_rules_step(notification_rules_t *rules, const notification_config_t *config,
                                              int64_t utc_seconds, int64_t monotonic_seconds,
                                              notification_signal_t walk, notification_signal_t breath,
                                              notification_signal_t motion, bool pause_inactivity);
