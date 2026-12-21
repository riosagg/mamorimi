/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "notification_rules.h"

enum { MAX_COUNT = 10000, JST_OFFSET = 9 * 3600 };

unsigned notification_signals(const notification_config_t *config)
{
    static const unsigned legacy[] = {DETECT_WALK, DETECT_BREATH, DETECT_WALK | DETECT_BREATH};
    return config->signals ? config->signals & DETECT_ALL : config->source <= QUIET_EITHER ? legacy[config->source] : 0;
}

bool notification_count_selected(const notification_config_t *config, unsigned flag)
{
    return (!config->signals && flag != DETECT_MOTION) || (notification_signals(config) & flag);
}

unsigned notification_streak_limit(const notification_config_t *config)
{
    return config->start_minute == config->end_minute ? MAX_STREAK_MINUTES : MINUTES_PER_DAY;
}

bool notification_config_valid(const notification_config_t *config)
{
    bool effective = config->summary || config->quiet_minutes || config->streak_minutes
        || (notification_count_selected(config, DETECT_WALK) && config->walk_count)
        || (notification_count_selected(config, DETECT_BREATH) && config->breath_count)
        || (notification_count_selected(config, DETECT_MOTION) && config->motion_count);
    return config->start_minute < MINUTES_PER_DAY && config->end_minute < MINUTES_PER_DAY
        && config->walk_count <= MAX_COUNT && config->breath_count <= MAX_COUNT && config->motion_count <= MAX_COUNT
        && config->quiet_minutes <= MINUTES_PER_DAY && config->streak_minutes <= notification_streak_limit(config)
        && config->source <= QUIET_EITHER && config->signals <= DETECT_NONE && !config->reserved
        && config->enabled <= 1 && config->summary <= 1 && config->all <= 1
        && (!config->enabled || (notification_signals(config) && effective));
}

static void count_detection(notification_signal_t signal, bool *active, uint32_t *valid, uint32_t *count,
                            uint32_t *last, uint32_t second)
{
    if (signal == SIGNAL_UNKNOWN) {
        return;
    }
    ++*valid;
    bool detected = signal == SIGNAL_DETECTED;
    if (detected && !*active) {
        ++*count;
        *last = second + 1;
    }
    *active = detected;
}

static notification_signal_t quiet_signal(const notification_config_t *config, notification_signal_t walk,
                                          notification_signal_t breath, notification_signal_t motion)
{
    const notification_signal_t values[] = {walk, motion, breath};
    unsigned mask = notification_signals(config);
    bool unknown = !mask;
    for (unsigned i = 0; i < 3; ++i) {
        if (!(mask & (1U << i))) continue;
        if (values[i] == SIGNAL_DETECTED) return SIGNAL_DETECTED;
        if (values[i] != SIGNAL_QUIET) unknown = true;
    }
    return unknown ? SIGNAL_UNKNOWN : SIGNAL_QUIET;
}

bool notification_rules_match(const notification_config_t *config, const notification_counts_t *counts,
                              bool pause_inactivity)
{
    const uint32_t limits[] = {
        notification_count_selected(config, DETECT_WALK) ? config->walk_count : 0,
        notification_count_selected(config, DETECT_BREATH) ? config->breath_count : 0,
        notification_count_selected(config, DETECT_MOTION) ? config->motion_count : 0,
        config->quiet_minutes * 60U, config->streak_minutes * 60U};
    const uint32_t values[] = {counts->walk, counts->breath, counts->motion, counts->quiet, counts->streak};
    unsigned selected = 0, met = 0;
    for (unsigned i = 0; i < sizeof(limits) / sizeof(limits[0]); ++i) {
        if (limits[i]) {
            ++selected;
            met += (!pause_inactivity || i < 3) && values[i] >= limits[i];
        }
    }
    return selected && (config->all ? met == selected : met != 0);
}

// During the wait keep tracking episode boundaries without accumulating hits.
// An ongoing reaction (even across midnight) must end before it can count again.
static void track_episodes(notification_rules_t *r, notification_signal_t walk,
                           notification_signal_t breath, notification_signal_t motion)
{
    if (walk != SIGNAL_UNKNOWN) r->walk_active = walk == SIGNAL_DETECTED;
    if (breath != SIGNAL_UNKNOWN) r->breath_active = breath == SIGNAL_DETECTED;
    if (motion != SIGNAL_UNKNOWN) r->motion_active = motion == SIGNAL_DETECTED;
}

static void restart_window(notification_rules_t *r, bool repeat, bool carry_idle)
{
    *r = (notification_rules_t){
        .next_hit_tick = repeat ? r->next_hit_tick : 0,
        .walk_active = repeat && r->walk_active,
        .breath_active = repeat && r->breath_active,
        .motion_active = repeat && r->motion_active,
        .counts.streak = carry_idle ? r->counts.streak : 0,
        .streak_notified = carry_idle && r->streak_notified,
        .idle_gap = carry_idle ? r->idle_gap : (idle_gap_t){0},
    };
}

static void reset_idle(notification_rules_t *r, idle_diagnostics_t *diag, unsigned reason)
{
    if (r->counts.streak) {
        diag->reset_reasons |= reason;
        if (reason & (IDLE_RESET_GAP | IDLE_RESET_RECOVERY | IDLE_RESET_WIFI | IDLE_RESET_WIFI_RECOVERY)) {
            diag->gap_reset = true;
            diag->interrupted_streak = r->counts.streak;
        }
    }
    r->counts.streak = 0;
    r->idle_gap = (idle_gap_t){0};
    r->streak_notified = r->fired = false;
}

// Only the new inactivity rule can bridge a gap. Switching between missing
// samples, Wi-Fi loss and warm-up never restarts the overall deadline.
static void hold_idle(notification_rules_t *r, idle_diagnostics_t *diag, int64_t seconds,
                      notification_phase_t phase)
{
    if (!r->counts.streak || seconds <= 0) return;
    idle_gap_t *gap = &r->idle_gap;
    gap->disconnected = phase == OBS_DISCONNECTED;
    gap->wifi |= gap->disconnected || phase == OBS_RECONNECTED;
    gap->wifi_held = gap->wifi;
    // A skipped publication can span the deadline. Only log the first
    // excess second, even if the elapsed interval is much larger.
    int remaining = IDLE_MAX_HOLD_SECONDS - gap->held_seconds;
    gap->held_seconds += seconds > remaining ? remaining + 1 : (int)seconds;
    diag->held_seconds = gap->held_seconds;
    if (seconds > remaining) {
        unsigned reason = gap->disconnected ? IDLE_RESET_WIFI : gap->wifi ? IDLE_RESET_WIFI_RECOVERY :
                          phase == OBS_RECOVERING ? IDLE_RESET_RECOVERY : IDLE_RESET_GAP;
        reset_idle(r, diag, reason);
    }
}

static int overlap(int start, int end, int a, int b)
{
    int left = start > a ? start : a;
    int right = end < b ? end : b;
    return right > left ? right - left : 0;
}

// Count unpublished seconds outside the daily exclusion, even when the
// missing interval straddles midnight or an entire scheduled pause.
static int64_t skipped_idle_seconds(const notification_schedule_t *s, int64_t local_second, int64_t skipped)
{
    if (s->exclude_start == s->exclude_end) return skipped;
    int excluded = (s->exclude_end + MINUTES_PER_DAY - s->exclude_start) % MINUTES_PER_DAY * 60;
    int end = (local_second + SECONDS_PER_DAY - s->exclude_start * 60) % SECONDS_PER_DAY;
    int start = end - skipped % SECONDS_PER_DAY;
    int64_t paused = skipped / SECONDS_PER_DAY * excluded;
    paused += overlap(start, end, 0, excluded);
    paused += overlap(start, end, -SECONDS_PER_DAY, excluded - SECONDS_PER_DAY);
    return skipped - paused;
}

static notification_result_t step(notification_rules_t *rules, const notification_config_t *config,
                                  int64_t utc_seconds, int64_t monotonic_seconds,
                                  notification_observation_t obs, bool pause_inactivity,
                                  const notification_schedule_t *schedule, bool idle_only, unsigned repeat_minutes)
{
    notification_result_t event = {0};
    notification_signal_t raw = quiet_signal(config, obs.walk, obs.breath, obs.motion);
    if (idle_only) {
        // CSV distinguishes missing samples from the recovery part of the same pause.
        event.idle.missing = obs.phase == OBS_MISSING || obs.phase == OBS_DISCONNECTED || obs.phase == OBS_RECONNECTED ||
            (obs.phase == OBS_READY && raw == SIGNAL_UNKNOWN && notification_signals(config));
    }
    if (!config->enabled || utc_seconds <= 0) {
        if (idle_only && rules->counts.streak)
            event.idle.reset_reasons = config->enabled ? IDLE_RESET_CLOCK : IDLE_RESET_SETTINGS;
        restart_window(rules, config->enabled && repeat_minutes, false);
        return event;
    }

    int64_t local = utc_seconds + JST_OFFSET;
    int64_t local_second = local % SECONDS_PER_DAY;
    int minutes = (config->end_minute + MINUTES_PER_DAY - config->start_minute) % MINUTES_PER_DAY;
    int start_minute = minutes ? config->start_minute : 0;
    int64_t elapsed = (local_second + SECONDS_PER_DAY - start_minute * 60) % SECONDS_PER_DAY;
    int64_t window = local - elapsed;
    bool in_window = !minutes || elapsed < minutes * 60;
    int64_t elapsed_ticks = monotonic_seconds - rules->last_tick;
    int64_t clock_jump = utc_seconds - rules->last_time - elapsed_ticks;

    if (rules->last_time && (clock_jump < -5 || clock_jump > 5)) {
        if (idle_only && rules->counts.streak) event.idle.reset_reasons = IDLE_RESET_CLOCK;
        restart_window(rules, repeat_minutes, false);
    }
    if (pause_inactivity) {
        if (idle_only) reset_idle(rules, &event.idle, IDLE_RESET_TRAVEL);
        rules->counts.quiet = rules->counts.streak = rules->counts.quiet_valid = 0;
    }
    if (idle_only && obs.phase == OBS_CALIBRATING)
        reset_idle(rules, &event.idle, IDLE_RESET_CALIBRATION);
    bool ready = obs.phase == OBS_READY;
    notification_signal_t walk = ready ? obs.walk : SIGNAL_UNKNOWN;
    notification_signal_t breath = ready ? obs.breath : SIGNAL_UNKNOWN;
    notification_signal_t motion = ready ? obs.motion : SIGNAL_UNKNOWN;
    if (rules->active && (!in_window || rules->window != window)) {
        event.summary = config->summary;
        event.completed = rules->counts;
        // Midnight closes the daily totals, but does not interrupt all-day monitoring.
        bool carry = !minutes && config->streak_minutes && rules->counts.streak;
        if (idle_only && !carry && rules->counts.streak) event.idle.reset_reasons |= IDLE_RESET_WINDOW;
        // An all-day count restarts at midnight. Preserve reaction edges if
        // the preceding second belonged to an overnight exclusion.
        bool overnight_pause = !minutes && !idle_only && schedule &&
                               schedule->exclude_start > schedule->exclude_end;
        restart_window(rules, repeat_minutes || overnight_pause, carry);
    }
    if (repeat_minutes && rules->next_hit_tick && monotonic_seconds >= rules->next_hit_tick) {
        rules->next_hit_tick = 0;
        rules->fired = false;
        rules->counts = (notification_counts_t){0};
    }
    if (repeat_minutes && !in_window) track_episodes(rules, walk, breath, motion);
    if (in_window) {
        if (!rules->active) {
            rules->active = true;
            rules->window = window;
        }
        bool skip = repeat_minutes && rules->next_hit_tick;
        // A scheduled pause is neither activity nor missing data. Keep the preceding
        // counts and advance the clocks so that the next observed second can resume.
        if (schedule && schedule->exclude_start != schedule->exclude_end) {
            unsigned minute = local_second / 60;
            unsigned a = schedule->exclude_start, b = schedule->exclude_end;
            skip |= a < b ? minute >= a && minute < b : minute >= a || minute < b;
        }
        if (idle_only && rules->counts.streak && elapsed_ticks > 1) {
            int64_t skipped = skipped_idle_seconds(schedule, local_second, elapsed_ticks - 1);
            hold_idle(rules, &event.idle, skipped, rules->idle_gap.disconnected ? OBS_DISCONNECTED : OBS_MISSING);
        }
        if (skip) {
            // Track link state for diagnostics, but freeze the five-minute timer.
            if (idle_only && rules->counts.streak) {
                idle_gap_t *gap = &rules->idle_gap;
                gap->disconnected = obs.phase == OBS_DISCONNECTED;
                if (gap->disconnected || obs.phase == OBS_RECONNECTED) gap->wifi = true;
                if (ready && raw != SIGNAL_UNKNOWN) gap->wifi = gap->wifi_held;
            }
            // A reaction that started during an exclusion isn't a new hit at its end.
            if (!idle_only) track_episodes(rules, walk, breath, motion);
            if (!idle_only && elapsed_ticks != 1) rules->counts.streak = 0;
            rules->last_tick = monotonic_seconds;
            rules->last_time = utc_seconds;
            return event;
        }
        if (notification_count_selected(config, DETECT_WALK)) count_detection(walk, &rules->walk_active, &rules->counts.walk_valid, &rules->counts.walk,
                        &rules->counts.last_walk, local_second);
        if (notification_count_selected(config, DETECT_BREATH)) count_detection(breath, &rules->breath_active, &rules->counts.breath_valid, &rules->counts.breath,
                        &rules->counts.last_breath, local_second);
        if (notification_count_selected(config, DETECT_MOTION)) count_detection(motion, &rules->motion_active, &rules->counts.motion_valid,
                        &rules->counts.motion, &rules->counts.last_motion, local_second);
        notification_signal_t signal = pause_inactivity || !ready ? SIGNAL_UNKNOWN : raw;
        rules->counts.quiet_valid += signal != SIGNAL_UNKNOWN;
        rules->counts.quiet += signal == SIGNAL_QUIET;
        if (idle_only) {
            if (elapsed_ticks <= 0) reset_idle(rules, &event.idle, IDLE_RESET_CLOCK);
            if (raw == SIGNAL_DETECTED && obs.phase != OBS_DISCONNECTED)
                reset_idle(rules, &event.idle, IDLE_RESET_ACTIVITY);
            else if (signal == SIGNAL_UNKNOWN)
                hold_idle(rules, &event.idle, 1, ready ? OBS_MISSING : obs.phase);
            else rules->idle_gap = (idle_gap_t){0};
        } else if (elapsed_ticks != 1 || signal != SIGNAL_QUIET) {
            rules->counts.streak = 0;
            rules->streak_notified = false;
        }
        if (signal == SIGNAL_QUIET && rules->counts.streak < UINT32_MAX) ++rules->counts.streak;

        if (!rules->fired && (!idle_only || signal == SIGNAL_QUIET)) {
            // Suppress repeats of the same streak without blocking other daily OR conditions.
            notification_counts_t eligible = rules->counts;
            if (rules->streak_notified) eligible.streak = 0;
            if (notification_rules_match(config, &eligible, pause_inactivity)) {
                rules->fired = true;
                event.match = true;
                if (repeat_minutes) rules->next_hit_tick = monotonic_seconds + 60LL * repeat_minutes;
                if (config->streak_minutes && eligible.streak >= config->streak_minutes * 60U)
                    rules->streak_notified = true;
            }
        }
    }
    rules->last_tick = monotonic_seconds;
    rules->last_time = utc_seconds;
    return event;
}

notification_result_t notification_rules_step(notification_rules_t *rules, const notification_config_t *config,
                                              int64_t utc_seconds, int64_t monotonic_seconds,
                                              notification_signal_t walk, notification_signal_t breath,
                                              notification_signal_t motion, bool pause_inactivity)
{
    notification_observation_t obs = {walk, breath, motion, OBS_READY};
    return step(rules, config, utc_seconds, monotonic_seconds, obs, pause_inactivity, NULL, false, 0);
}

notification_plan_t notification_plan_default(void)
{
    return (notification_plan_t){
        .version = NOTIFY_PLAN_VERSION, .hit = {.signals = DETECT_WALK | DETECT_MOTION, .start = 360, .end = 720},
        .idle = {.signals = DETECT_WALK | DETECT_MOTION}, .minutes = MINUTES_PER_DAY,
        .walk = 1, .motion = 1, .breath = 1,
    };
}

static notification_check_t check_schedule(const notification_schedule_t *s, int minutes)
{
    if (s->enabled > 1 || s->signals > DETECT_ALL || s->start >= MINUTES_PER_DAY || s->end >= MINUTES_PER_DAY
        || s->exclude_start >= MINUTES_PER_DAY || s->exclude_end >= MINUTES_PER_DAY) return PLAN_BAD_VALUE;
    if (!s->enabled) return PLAN_OK;
    if (!s->signals) return PLAN_NO_SIGNALS;
    if (s->start == s->end) return PLAN_OK; // A daily pause can extend the elapsed time beyond 72 hours.
    int end = s->end + (s->end < s->start ? MINUTES_PER_DAY : 0);
    int available = end - s->start;
    int a = s->exclude_start;
    int b = s->exclude_end + (s->exclude_end < a ? MINUTES_PER_DAY : 0);
    for (int d = -MINUTES_PER_DAY; d <= MINUTES_PER_DAY; d += MINUTES_PER_DAY)
        available -= overlap(s->start, end, a+d, b+d);
    if (!available) return PLAN_EMPTY_WINDOW;
    return minutes > available ? PLAN_TOO_LONG : PLAN_OK;
}

notification_check_t notification_plan_check(const notification_plan_t *p)
{
    if (p->version != NOTIFY_PLAN_VERSION || p->repeat_minutes > MAX_REPEAT_MINUTES
        || p->summary > 1 || p->summary_start >= MINUTES_PER_DAY
        || p->summary_end >= MINUTES_PER_DAY || !p->minutes || p->minutes > MAX_STREAK_MINUTES
        || !p->walk || p->walk > MAX_COUNT || !p->motion || p->motion > MAX_COUNT
        || !p->breath || p->breath > MAX_COUNT) return PLAN_BAD_VALUE;
    if (p->summary && !(p->hit.signals | p->idle.signals)) return PLAN_NO_SIGNALS;
    notification_check_t check = check_schedule(&p->hit, 0);
    return check == PLAN_OK ? check_schedule(&p->idle, p->minutes) : check;
}

// Project the v1/v2 settings for editing. A true result requires explicit
// confirmation: the old condition must keep running until then.
bool notification_plan_import(const notification_config_t *old, notification_plan_t *p)
{
    *p = notification_plan_default();
    unsigned selected = notification_signals(old);
    unsigned hit = 0;
    if (old->walk_count && notification_count_selected(old, DETECT_WALK)) hit |= DETECT_WALK;
    if (old->motion_count && notification_count_selected(old, DETECT_MOTION)) hit |= DETECT_MOTION;
    if (old->breath_count && notification_count_selected(old, DETECT_BREATH)) hit |= DETECT_BREATH;
    p->walk = old->walk_count ? old->walk_count : 1;
    p->motion = old->motion_count ? old->motion_count : 1;
    p->breath = old->breath_count ? old->breath_count : 1;
    p->hit.start = p->idle.start = p->summary_start = old->start_minute;
    p->hit.end = p->idle.end = p->summary_end = old->end_minute;
    p->hit.signals = hit ? hit : selected;
    p->idle.signals = selected;
    p->hit.enabled = old->enabled && hit;
    p->idle.enabled = old->enabled && old->streak_minutes;
    p->summary = old->enabled && old->summary;
    if (old->streak_minutes) p->minutes = old->streak_minutes;
    // A short v2 inactivity rule was limited to one alert per window. Even a
    // single such rule can now fire twice after intervening activity.
    unsigned window = (old->end_minute + MINUTES_PER_DAY - old->start_minute) % MINUTES_PER_DAY;
    bool can_rearm = old->streak_minutes &&
        (window ? 2U * old->streak_minutes < window : old->streak_minutes < MINUTES_PER_DAY);
    return old->quiet_minutes || can_rearm || (hit && old->streak_minutes) || (hit && hit != selected)
        || (hit & (hit - 1)) || notification_plan_check(p) != PLAN_OK;
}

unsigned notification_plan_signals(const notification_plan_t *p)
{
    if (!p->hit.enabled && !p->idle.enabled) return p->hit.signals | p->idle.signals;
    return (p->hit.enabled ? p->hit.signals : 0) | (p->idle.enabled ? p->idle.signals : 0);
}

notification_config_t notification_plan_rule(const notification_plan_t *p, notification_kind_t kind)
{
    if (kind == NOTICE_SUMMARY) {
        unsigned signals = notification_plan_signals(p);
        return (notification_config_t){.enabled=p->summary, .summary=p->summary,
            .start_minute=p->summary_start, .end_minute=p->summary_end, .signals=signals ? signals : DETECT_NONE};
    }
    const notification_schedule_t *s = kind == NOTICE_HIT ? &p->hit : &p->idle;
    notification_config_t cfg = {.enabled=s->enabled, .start_minute=s->start, .end_minute=s->end,
                                 .signals=s->signals ? s->signals : DETECT_NONE};
    if (kind == NOTICE_IDLE) cfg.streak_minutes = p->minutes;
    else {
        cfg.walk_count = p->walk;
        cfg.motion_count = p->motion;
        cfg.breath_count = p->breath;
    }
    return cfg;
}

notification_result_t notification_plan_observe(notification_rules_t *rules, const notification_plan_t *p,
                                                notification_kind_t kind, int64_t utc, int64_t tick,
                                                notification_observation_t obs, bool traveling)
{
    notification_config_t cfg = notification_plan_rule(p, kind);
    const notification_schedule_t *s = kind == NOTICE_HIT ? &p->hit : kind == NOTICE_IDLE ? &p->idle : NULL;
    notification_result_t event = step(rules, &cfg, utc, tick, obs, traveling, s, kind == NOTICE_IDLE,
                                       kind == NOTICE_HIT ? p->repeat_minutes : 0);
    if (kind == NOTICE_IDLE) event.idle.streak_seconds = rules->counts.streak;
    return event;
}

notification_result_t notification_plan_step(notification_rules_t *rules, const notification_plan_t *p,
                                             notification_kind_t kind, int64_t utc, int64_t tick,
                                             notification_signal_t walk, notification_signal_t breath,
                                             notification_signal_t motion, bool traveling)
{
    notification_observation_t obs = {walk, breath, motion, OBS_READY};
    return notification_plan_observe(rules, p, kind, utc, tick, obs, traveling);
}
