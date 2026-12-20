/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "debug_log.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

_Static_assert(sizeof(debug_minute_t) == DEBUG_ROW_BYTES, "Check diagnostic RAM budget");
_Static_assert(IDLE_MAX_HOLD_SECONDS + 1 <= DEBUG_GAP_MAX_SECONDS, "Hold timeout must fit in the log");
_Static_assert(IDLE_MAX_HOLD_SECONDS >= 60, "At most one timeout per minute");

struct debug_log {
    debug_minute_t rows[DEBUG_MINUTES];
    int64_t start, end;
    uint32_t session, min_heap, max_processing_us, share_generation;
    uint32_t gap_s, max_gap_s;
    debug_limits_t limits[DEBUG_LIMIT_SETS];
    uint32_t revision;
    uint32_t telegram_revision, shared_since;
    bool active[3];
    struct {
        uint64_t sum[3];
        unsigned samples[3];
        uint8_t events[3], detected[3];
    } current;
};

_Static_assert(sizeof(debug_log_t) <= 29 * 1024, "Check total diagnostic RAM budget");

size_t debug_log_size(void)
{
    return sizeof(debug_log_t);
}

debug_log_t *debug_log_create(int64_t start, uint32_t session)
{
    if (!session) return NULL;
    debug_log_t *log = calloc(1, sizeof(*log));
    if (log) {
        log->start = log->end = start;
        log->session = session;
        log->min_heap = UINT32_MAX;
    }
    return log;
}

void debug_log_destroy(debug_log_t *log)
{
    if (!log) return;
    volatile unsigned char *p = (volatile unsigned char *)log;
    for (size_t i = 0; i < sizeof(*log); ++i) p[i] = 0;
    free(log);
}

// Samples are labeled by the end of each second. Slot 0 holds (start, start+60].
static int64_t last_minute(const debug_log_t *log)
{
    return log->end == log->start ? -1 : (log->end - log->start - 1) / 60;
}

debug_status_t debug_log_status(const debug_log_t *log)
{
    if (!log) return (debug_status_t){0};
    int64_t count = last_minute(log) + 1;
    return (debug_status_t){log->session, count > DEBUG_MINUTES ? DEBUG_MINUTES : (unsigned)count,
                            log->telegram_revision};
}

// The grant lives only in this recording. A new pairing gets a new revision.
bool debug_log_share(debug_log_t *log, uint32_t session, uint32_t revision, int64_t now)
{
    if (!log || log->session != session || (revision && (now <= 0 || now > UINT32_MAX))) return false;
    if (revision && revision != log->telegram_revision) ++log->share_generation;
    log->telegram_revision = revision;
    log->shared_since = revision ? (uint32_t)now : 0;
    return true;
}

// Bind a button and an in-flight export to one recording and one grant.
// Off/on within the same clock second must not revive an earlier button.
uint64_t debug_log_grant(const debug_log_t *log, uint32_t revision)
{
    if (!log || !revision || revision != log->telegram_revision) return 0;
    return ((uint64_t)log->session << 32) | log->share_generation;
}

bool debug_log_allowed(const debug_log_t *log, const debug_telegram_request_t *request)
{
    return log && (!request || (request->grant && request->grant == debug_log_grant(log, request->revision) &&
                                request->requested >= log->shared_since));
}

static uint16_t add_frames(uint16_t before, unsigned count)
{
    return count > (unsigned)UINT16_MAX - before ? UINT16_MAX : before + count;
}

static unsigned mean(const debug_log_t *log, unsigned i)
{
    unsigned n = log->current.samples[i];
    return n ? (log->current.sum[i] + n / 2) / n : UINT32_MAX;
}

void debug_log_record(debug_log_t *log, const measurement_snapshot_t *s, thresholds_t limits,
                      uint32_t free_heap, idle_diagnostics_t idle)
{
    if (!log || s->second <= log->end) return;
    int64_t skipped = s->second - log->end - 1;
    int64_t previous = last_minute(log);
    log->end = s->second;
    int64_t minute = last_minute(log);
    if (previous != minute) {
        // Expire by elapsed time, including seconds without a publication.
        // Never turn a missing minute into sixty observations of quiet.
        if (minute - previous >= DEBUG_MINUTES) memset(log->rows, 0, sizeof(log->rows));
        else for (int64_t i = previous + 1; i <= minute; ++i)
            log->rows[i % DEBUG_MINUTES] = (debug_minute_t){0};
        memset(&log->current, 0, sizeof(log->current));
    }
    if (!log->limits[0].values.walk || log->revision != s->threshold_revision) {
        log->revision = s->threshold_revision;
        memmove(log->limits + 1, log->limits, (DEBUG_LIMIT_SETS - 1) * sizeof(debug_limits_t));
        log->limits[0] = (debug_limits_t){s->second - 1, limits};
    }
    if (free_heap < log->min_heap) log->min_heap = free_heap;
    if (s->processing_us > log->max_processing_us)
        log->max_processing_us = s->processing_us > UINT32_MAX ? UINT32_MAX : (uint32_t)s->processing_us;

    debug_minute_t *r = &log->rows[minute % DEBUG_MINUTES];
    // Keep runs across minute boundaries. Attribute skipped publications
    // to the next available row, without rewriting a frozen snapshot.
    int64_t run = skipped || idle.missing ? log->gap_s + skipped + idle.missing : 0;
    uint32_t gap = run > UINT32_MAX ? UINT32_MAX : (uint32_t)run;
    if (gap > log->max_gap_s) log->max_gap_s = gap;
    if (gap > r->gap_max_s) r->gap_max_s = gap > DEBUG_GAP_MAX_SECONDS ? DEBUG_GAP_MAX_SECONDS : (unsigned)gap;
    log->gap_s = idle.missing ? gap : 0;
    if (idle.held_seconds > r->idle_hold_max_s) r->idle_hold_max_s = idle.held_seconds;
    if (idle.gap_reset) r->idle_gap_resets = 1;
    r->wifi_disconnects += idle.wifi_disconnect;
    r->wifi_disconnected_s += idle.wifi_offline;
    r->wifi_reconnects += idle.wifi_reconnect;
    r->idle_reset_reasons |= idle.reset_reasons;
    r->idle_streak_s = idle.streak_seconds;
    const detection_t *d = &s->detection;
    const detection_signals_t *signals = &s->signals;
    r->frames = add_frames(r->frames, s->counts.accepted);
    r->isolated = add_frames(r->isolated, d->isolated);
    // Keep elapsed time and receiver diagnostics, without scoring the trial as activity.
    if (s->calibrating) {
        r->walk_mean = (uint16_t)mean(log, 0);
        r->motion_mean = (uint16_t)mean(log, 1);
        r->breath_mean = mean(log, 2);
        return;
    }
    r->blocked += signals->breath_blocked;
    const notification_signal_t states[] = {signals->walk, signals->motion, signals->breath};
    const int scores[] = {d->walk, d->motion, signals->breath_blocked ? SCORE_UNKNOWN : d->breath};
    for (int i = 0; i < 3; ++i) {
        if (scores[i] >= 0) {
            log->current.sum[i] += (unsigned)scores[i];
            ++log->current.samples[i];
        }
        if (states[i] == SIGNAL_UNKNOWN) continue;
        ++r->valid[i];
        if (states[i] == SIGNAL_DETECTED) {
            ++log->current.detected[i];
            if (!log->active[i]) ++log->current.events[i];
        }
        log->active[i] = states[i] == SIGNAL_DETECTED;
    }

    r->walk_events = log->current.events[0];
    r->motion_events = log->current.events[1];
    r->breath_events = log->current.events[2];
    r->walk_detected = log->current.detected[0];
    r->motion_detected = log->current.detected[1];
    r->breath_detected = log->current.detected[2];
    // Means are bounded by the physical normalized scores. The all-ones
    // sentinel is reserved for a minute without a computable score.
    r->walk_mean = (uint16_t)mean(log, 0);
    r->motion_mean = (uint16_t)mean(log, 1);
    r->breath_mean = mean(log, 2);
    if (scores[0] > r->walk_max) r->walk_max = scores[0];
    if (scores[1] > r->motion_max) r->motion_max = scores[1];
    if (scores[2] > 0 && (unsigned)scores[2] > r->breath_max) {
        r->breath_max = scores[2];
        r->rate10 = d->breaths_tenths;
        r->concentration = d->concentration;
    }
}

bool debug_log_snapshot(const debug_log_t *log, debug_export_t *v)
{
    debug_status_t status = debug_log_status(log);
    if (!status.minutes) return false;
    int64_t last = last_minute(log), first = last - status.minutes + 1;
    *v = (debug_export_t){
        .start = log->start, .end = log->end, .first_minute = first, .last_minute = last,
        .oldest = log->rows[first % DEBUG_MINUTES], .newest = log->rows[last % DEBUG_MINUTES],
        .session = log->session, .min_heap = log->min_heap, .max_processing_us = log->max_processing_us,
        .max_gap_s = log->max_gap_s,
    };
    memcpy(v->limits, log->limits, sizeof(v->limits));
    return true;
}

bool debug_log_read(const debug_log_t *log, const debug_export_t *v,
                    int64_t minute, debug_minute_t *out)
{
    if (!log || log->session != v->session || minute < v->first_minute || minute > v->last_minute)
        return false;
    if (minute == v->first_minute) *out = v->oldest;
    else if (minute == v->last_minute) *out = v->newest;
    else if (last_minute(log) - minute >= DEBUG_MINUTES) return false;
    else *out = log->rows[minute % DEBUG_MINUTES];
    return true;
}

const char debug_csv_header[] =
    "start_jst,uptime_s,span_s,improved,walk_limit,motion_limit,breath_limit,"
    "walk_mean,walk_max,walk_events,walk_detected_s,walk_valid_s,"
    "motion_mean,motion_max,motion_events,motion_detected_s,motion_valid_s,"
    "breath_mean,breath_max,breath_events,breath_detected_s,breath_valid_s,"
    "breath_blocked_s,peak_cycles_per_min_x10,peak_concentration_pct,"
    "frames,isolated,session_min_free_bytes,session_max_processing_us,"
    "gap_max_s,idle_hold_max_s,idle_gap_resets,session_max_gap_s,"
    "wifi_disconnects,wifi_disconnected_s,wifi_reconnects,idle_reset_reason,idle_streak_s\r\n";

static void pair(char buffer[24], bool valid, unsigned a, unsigned b)
{
    if (valid) snprintf(buffer, 24, "%u,%u", a, b);
    else strcpy(buffer, ",");
}

int debug_csv_row(const debug_export_t *v, int64_t minute, const debug_minute_t *r,
                  int64_t boot_utc, char *line, size_t size)
{
    int64_t start = v->start + minute * 60;
    int64_t span = minute == v->last_minute ? v->end - start : 60;
    char when[24] = "", limits[32] = ",,", walk[24], motion[24], breath[24], peak[24];
    if (boot_utc) {
        time_t jst = boot_utc + start + 9 * 3600;
        struct tm local;
        if (gmtime_r(&jst, &local)) strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &local);
    }
    // Newest first. Leave a mixed minute or an expired setting blank.
    for (unsigned i = 0; i < DEBUG_LIMIT_SETS; ++i) {
        const debug_limits_t *entry = &v->limits[i];
        if (entry->since >= start + span) continue;
        if (entry->since <= start && entry->values.walk)
            snprintf(limits, sizeof(limits), "%u,%u,%u", entry->values.walk,
                     entry->values.motion, entry->values.breath);
        break;
    }
    pair(walk, r->frames && r->walk_mean != UINT16_MAX, r->walk_mean, r->walk_max);
    pair(motion, r->frames && r->motion_mean != UINT16_MAX, r->motion_mean, r->motion_max);
    pair(breath, r->frames && r->breath_mean != UINT32_MAX, r->breath_mean, r->breath_max);
    pair(peak, r->rate10 != 0, r->rate10, r->concentration);
    static const struct { unsigned flag; const char *label; } causes[] = {
        {IDLE_RESET_ACTIVITY, "activity"}, {IDLE_RESET_GAP, "gap"}, {IDLE_RESET_RECOVERY, "recovery"},
        {IDLE_RESET_WIFI, "wifi"}, {IDLE_RESET_WIFI_RECOVERY, "wifi_recovery"},
        {IDLE_RESET_CLOCK, "clock"}, {IDLE_RESET_CALIBRATION, "calibration"},
        {IDLE_RESET_TRAVEL, "travel"}, {IDLE_RESET_WINDOW, "window"}, {IDLE_RESET_SETTINGS, "settings"},
    };
    char reasons[96] = "";
    size_t used = 0;
    for (unsigned i = 0; i < sizeof(causes) / sizeof(causes[0]); ++i) {
        if (!(r->idle_reset_reasons & causes[i].flag)) continue;
        int len = snprintf(reasons + used, sizeof(reasons) - used, "%s%s", used ? "|" : "", causes[i].label);
        if (len < 0 || (size_t)len >= sizeof(reasons) - used) return -1;
        used += len;
    }
    int n = snprintf(line, size,
        "%s,%" PRId64 ",%" PRId64 ",%d,%s,%s,%u,%u,%u,%s,%u,%u,%u,%s,%u,%u,%u,"
        "%u,%s,%u,%u,%" PRIu32 ",%" PRIu32 ",%u,%u,%u,%" PRIu32 ",%u,%u,%u,%s,%" PRIu32 "\r\n",
        when, start, span, IMPROVED_DETECTION, limits,
        walk, r->walk_events, r->walk_detected, r->valid[0],
        motion, r->motion_events, r->motion_detected, r->valid[1],
        breath, r->breath_events, r->breath_detected, r->valid[2],
        r->blocked, peak, r->frames, r->isolated, v->min_heap, v->max_processing_us,
        r->gap_max_s, r->idle_hold_max_s, r->idle_gap_resets, v->max_gap_s,
        r->wifi_disconnects, r->wifi_disconnected_s, r->wifi_reconnects, reasons, r->idle_streak_s);
    return n > 0 && (size_t)n < size ? n : -1;
}
