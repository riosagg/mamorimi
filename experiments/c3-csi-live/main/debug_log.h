/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "measurement.h"

#include <stddef.h>

enum { DEBUG_MINUTES = 12 * 60, DEBUG_ROW_BYTES = 40, DEBUG_CSV_LINE = 384, DEBUG_LIMIT_SETS = 8 };

enum { DEBUG_GAP_BITS = 9, DEBUG_GAP_MAX_SECONDS = (1 << DEBUG_GAP_BITS) - 1 };

typedef struct debug_log debug_log_t;

// Scores in walk, motion, breath order. Durations are seconds per minute.
typedef struct {
    uint32_t breath_mean, breath_max;
    uint16_t walk_mean, walk_max, motion_mean, motion_max;
    uint16_t frames, isolated;
    uint8_t valid[3], rate10;
    // RAM only. At most 30 rising edges per signal and 60 sampled link
    // transitions per minute. Hold times include the first excess second.
    // Two five-minute timeouts cannot occur in the same minute.
    unsigned walk_events:5, motion_events:5, breath_events:5, idle_gap_resets:1;
    unsigned blocked:6, idle_reset_reasons:10;
    unsigned walk_detected:6, motion_detected:6, breath_detected:6;
    unsigned concentration:7, wifi_disconnects:6;
    unsigned gap_max_s:DEBUG_GAP_BITS, idle_hold_max_s:DEBUG_GAP_BITS;
    unsigned wifi_reconnects:6, wifi_disconnected_s:6;
    uint32_t idle_streak_s;
} debug_minute_t;

typedef struct {
    uint32_t session;
    unsigned minutes;
    uint32_t telegram_revision;
} debug_status_t;

typedef struct {
    uint32_t revision;
    int64_t requested;
    uint64_t grant;
} debug_telegram_request_t;

typedef struct {
    int64_t since;
    thresholds_t values;
} debug_limits_t;

// A download freezes the two changing ends of the ring. Interior rows are
// immutable until overwritten. No network operations run under the log lock.
typedef struct {
    int64_t start, end, first_minute, last_minute;
    debug_minute_t oldest, newest;
    uint32_t session, min_heap, max_processing_us, max_gap_s;
    debug_limits_t limits[DEBUG_LIMIT_SETS];
} debug_export_t;

size_t debug_log_size(void);
debug_log_t *debug_log_create(int64_t start, uint32_t session);
void debug_log_destroy(debug_log_t *log);
debug_status_t debug_log_status(const debug_log_t *log);
bool debug_log_share(debug_log_t *log, uint32_t session, uint32_t revision, int64_t now);
uint64_t debug_log_grant(const debug_log_t *log, uint32_t revision);
bool debug_log_allowed(const debug_log_t *log, const debug_telegram_request_t *request);
void debug_log_record(debug_log_t *log, const measurement_snapshot_t *sample,
                      thresholds_t limits, uint32_t free_heap, idle_diagnostics_t idle);
bool debug_log_snapshot(const debug_log_t *log, debug_export_t *view);
bool debug_log_read(const debug_log_t *log, const debug_export_t *view,
                    int64_t minute, debug_minute_t *out);
// The device copies the snapshot and each row under its log lock. A NULL
// request is reserved for the authenticated local download.
uint64_t device_debug_grant(uint32_t revision);
bool device_debug_snapshot(debug_export_t *view, const debug_telegram_request_t *request);
bool device_debug_read(const debug_export_t *view, int64_t minute, debug_minute_t *row,
                       const debug_telegram_request_t *request);
extern const char debug_csv_header[];
int debug_csv_row(const debug_export_t *view, int64_t minute, const debug_minute_t *row,
                  int64_t boot_utc, char *line, size_t size);
