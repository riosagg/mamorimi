/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "debug_log.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { WINDOW = 12 * 60 * 60 };
static const thresholds_t limits = {.walk = 110, .motion = 120, .breath = 150};

static measurement_snapshot_t sample(int64_t second)
{
    return (measurement_snapshot_t){
        .second = second, .threshold_revision = 1, .processing_us = 321,
        .detection = {.walk = 100, .motion = 34, .breath = 234, .breaths_tenths = 144,
                      .concentration = 62, .isolated = 1},
        .counts.accepted = 10,
        .signals = {.walk = SIGNAL_QUIET, .motion = SIGNAL_QUIET, .breath = SIGNAL_DETECTED},
    };
}

static int columns(const char *text)
{
    int count = 1;
    for (; *text; ++text) count += *text == ',';
    return count;
}

static void check_csv(void)
{
    debug_log_t *log = debug_log_create(0, 3);
    assert(log && !debug_log_status(log).minutes);
    debug_export_t view;
    assert(!debug_log_snapshot(log, &view));
    measurement_snapshot_t s = sample(1);
    debug_log_record(log, &s, limits, 90000, (idle_diagnostics_t){0});
    debug_log_record(log, &s, limits, 100, (idle_diagnostics_t){0}); // duplicate
    s.second = 2;
    s.detection.walk = 113;
    s.detection.motion = 153;
    s.detection.breath = 1000000;
    s.processing_us = 456;
    s.signals = (detection_signals_t){SIGNAL_DETECTED, SIGNAL_DETECTED, SIGNAL_UNKNOWN, true};
    debug_log_record(log, &s, limits, 80000, (idle_diagnostics_t){0});
    s = sample(3);
    s.detection.breath = 100000;
    s.detection.breaths_tenths = 252;
    s.detection.concentration = 97;
    s.signals.walk = SIGNAL_UNKNOWN; // pending decision still has a raw score
    debug_log_record(log, &s, limits, 99000, (idle_diagnostics_t){0});
    assert(debug_log_snapshot(log, &view));
    debug_minute_t row;
    assert(debug_log_read(log, &view, 0, &row));
    assert(!debug_log_read(log, &view, 1, &row));
    assert(!debug_log_read(log, &view, -1, &row));
    char line[DEBUG_CSV_LINE], expected[DEBUG_CSV_LINE];
    assert(debug_csv_row(&view, 0, &row, 1704067200, line, 16) == -1);
    int n = debug_csv_row(&view, 0, &row, 1704067200, line, sizeof(line));
    snprintf(expected, sizeof(expected),
        "2024-01-01 09:00:00,0,3,%d,110,120,150,104,113,1,1,2,74,153,1,1,3,"
        "50117,100000,1,2,2,1,252,97,30,3,80000,456,0,0,0,0,0,0,0,,0\r\n", IMPROVED_DETECTION);
    assert(n == (int)strlen(expected) && !strcmp(line, expected));
    assert(columns(line) == 38 && columns(line) == columns(debug_csv_header));
    assert(strstr(debug_csv_header, ",gap_max_s,idle_hold_max_s,idle_gap_resets,session_max_gap_s,"
                  "wifi_disconnects,wifi_disconnected_s,wifi_reconnects,idle_reset_reason,idle_streak_s\r\n"));
    s = sample(4);
    s.signals.walk = SIGNAL_DETECTED;
    debug_log_record(log, &s, limits, 99111, (idle_diagnostics_t){0});
    assert(debug_log_read(log, &view, 0, &row) && row.frames == 30);
    assert(debug_log_snapshot(log, &view) && view.newest.walk_detected == 2 &&
           view.newest.walk_events == 1 && view.newest.frames == 40);
    debug_log_destroy(log);
}

static void check_rollover(void)
{
    debug_log_t *log = debug_log_create(100, UINT32_MAX);
    assert(log);
    debug_export_t before, after;
    debug_minute_t row;
    for (int t = 0; t <= 2 * WINDOW + 61; ++t) {
        measurement_snapshot_t s = sample(t + 100);
        s.detection.walk = (t - 1) / 60 + 1;
        debug_log_record(log, &s, limits, 80000, (idle_diagnostics_t){0});
        debug_status_t status = debug_log_status(log);
        assert(status.session == UINT32_MAX);
        assert(status.minutes == (t >= WINDOW ? DEBUG_MINUTES : (t + 59u) / 60u));
        if (t == WINDOW) {
            assert(debug_log_snapshot(log, &before));
            assert(before.first_minute == 0 && before.last_minute == 719);
            assert(before.oldest.walk_mean == 1 && before.newest.walk_mean == 720);
            assert(before.oldest.breath_events == 1 && before.newest.breath_events == 0);
            assert(before.newest.breath_detected == 60 && before.newest.frames == 600);
        } else if (t == WINDOW + 1) {
            assert(debug_log_snapshot(log, &after));
            assert(after.first_minute == 1 && after.last_minute == 720);
            assert(after.oldest.walk_mean == 2 && after.newest.walk_mean == 721);
            assert(after.newest.breath_detected == 1 && after.newest.frames == 10);
            // A download begun before rollover must still see its original rows.
            for (int i = 0; i < DEBUG_MINUTES; ++i) {
                assert(debug_log_read(log, &before, i, &row));
                assert(row.walk_mean == i + 1 && row.frames == 600);
                char line[DEBUG_CSV_LINE];
                assert(debug_csv_row(&before, i, &row, 0, line, sizeof(line)) > 0);
                assert(line[0] == ',' && columns(line) == columns(debug_csv_header));
            }
        } else if (t == WINDOW + 61) {
            assert(!debug_log_read(log, &before, 1, &row)); // stale interior row
        }
    }
    assert(debug_log_snapshot(log, &after));
    assert(after.last_minute == 1441 && after.first_minute == 722);
    for (int i = 722; i <= 1441; ++i) {
        assert(debug_log_read(log, &after, i, &row));
        assert(row.walk_mean == i + 1);
    }
    debug_log_destroy(log);
    log = debug_log_create(100, 2);
    assert(log && !debug_log_status(log).minutes);
    assert(!debug_log_read(log, &after, after.first_minute, &row));
    debug_log_destroy(log);
}

static void check_gaps(void)
{
    debug_log_t *log = debug_log_create(0, 1);
    measurement_snapshot_t s = sample(1);
    debug_log_record(log, &s, limits, 89000, (idle_diagnostics_t){0});
    s = (measurement_snapshot_t){.second = 121, .threshold_revision = 1,
        .detection = {.walk = -1, .motion = -1, .breath = -1}};
    debug_log_record(log, &s, limits, 88000, (idle_diagnostics_t){0});
    debug_export_t view;
    debug_minute_t row;
    char line[DEBUG_CSV_LINE];
    assert(debug_log_snapshot(log, &view));
    assert(view.first_minute == 0 && view.last_minute == 2);
    for (int i = 1; i <= 2; ++i) {
        assert(debug_log_read(log, &view, i, &row));
        assert(!row.frames && !row.valid[0] && !row.valid[1] && !row.valid[2]);
        assert(debug_csv_row(&view, i, &row, 0, line, sizeof(line)) > 0);
        assert(strstr(line, ",110,120,150,,,0,0,0,,,0,0,0,,,0,0,0,0,,,0,0,88000,321,"));
        assert(row.gap_max_s == (i == 1 ? 0 : 119) && view.max_gap_s == 119);
    }
    s = sample(121 + 2 * WINDOW);
    s.counts.accepted = s.detection.isolated = 70000;
    debug_log_record(log, &s, limits, 90000, (idle_diagnostics_t){0});
    assert(debug_log_snapshot(log, &view));
    assert(view.first_minute == 723 && view.last_minute == 1442);
    for (int i = 723; i < 1442; ++i) {
        assert(debug_log_read(log, &view, i, &row));
        assert(!row.frames && !row.valid[2] && !row.breath_events);
    }
    assert(view.newest.frames == UINT16_MAX && view.newest.isolated == UINT16_MAX);
    debug_log_destroy(log);
}

static void check_gap_storage(void)
{
    debug_log_t *log = debug_log_create(0, 1);
    debug_export_t before, after;
    for (int t = 1; t <= 210; ++t) {
        measurement_snapshot_t s = sample(t);
        if (t <= 60) {
            s.signals.walk = s.signals.motion = t % 2 ? SIGNAL_DETECTED : SIGNAL_QUIET;
            s.detection.concentration = 100;
            debug_log_record(log, &s, limits, 80000, (idle_diagnostics_t){0});
        } else {
            s.signals = (detection_signals_t){0};
            debug_log_record(log, &s, limits, 80000, (idle_diagnostics_t){.missing=true});
        }
        if (t == 75) assert(debug_log_snapshot(log, &before));
    }
    assert(before.max_gap_s == 15 && before.newest.gap_max_s == 15);
    assert(before.oldest.walk_events == 30 && before.oldest.motion_events == 30);
    assert(before.oldest.breath_detected == 60 && before.oldest.concentration == 100);
    assert(debug_log_snapshot(log, &after));
    assert(after.max_gap_s == 150 && after.newest.gap_max_s == 150);
    assert(!after.newest.idle_hold_max_s && !after.newest.idle_gap_resets);
    debug_log_destroy(log);
    log = debug_log_create(210, 2);
    measurement_snapshot_t s = sample(211);
    debug_log_record(log, &s, limits, 80000, (idle_diagnostics_t){0});
    assert(debug_log_snapshot(log, &after) && !after.max_gap_s);
    debug_log_destroy(log);
}

static void check_wifi(void)
{
    debug_log_t *log = debug_log_create(0, 6);
    debug_export_t view;
    char line[DEBUG_CSV_LINE];
    for (int t=1; t<=620; ++t) {
        measurement_snapshot_t s = sample(t);
        idle_diagnostics_t idle = {
            .missing = true, .wifi_disconnect = t==1, .wifi_offline = t<=300, .wifi_reconnect = t==301,
            .held_seconds = t<=301 ? t : 0, .gap_reset = t==301,
            .reset_reasons = t==301 ? IDLE_RESET_WIFI_RECOVERY : 0,
            .streak_seconds = t<=300 ? 259200 : 0,
        };
        debug_log_record(log, &s, limits, 80000, idle);
    }
    assert(debug_log_snapshot(log, &view) && view.max_gap_s==620 && view.newest.gap_max_s==511);
    assert(view.oldest.wifi_disconnects==1 && view.oldest.wifi_disconnected_s==60);
    assert(debug_csv_row(&view,0,&view.oldest,0,line,sizeof(line))>0);
    assert(strstr(line,",1,60,0,,259200\r\n"));
    debug_minute_t row;
    assert(debug_log_read(log,&view,4,&row));
    assert(debug_csv_row(&view,4,&row,0,line,sizeof(line))>0);
    assert(strstr(line,",300,300,0,620,0,60,0,,259200\r\n"));
    assert(debug_log_read(log,&view,5,&row));
    assert(debug_csv_row(&view,5,&row,0,line,sizeof(line))>0);
    assert(strstr(line,",360,301,1,620,0,0,1,wifi_recovery,0\r\n"));
    row.idle_reset_reasons=1023;
    row.idle_streak_s=UINT32_MAX;
    assert(debug_csv_row(&view,3,&row,1704067200,line,sizeof(line))>0);
    assert(columns(line)==38 && strstr(line,"activity|gap|recovery|wifi|wifi_recovery|clock|calibration|travel|window|settings,4294967295"));
    debug_log_destroy(log);
}

static void check_limits(void)
{
    debug_log_t *log = debug_log_create(0, 4);
    debug_export_t view;
    debug_minute_t row;
    char line[DEBUG_CSV_LINE];
    for (int i = 0; i <= DEBUG_LIMIT_SETS; ++i) {
        thresholds_t edit = limits;
        edit.walk += i;
        measurement_snapshot_t s = sample(60 * i + (i == 1 ? 20 : 1));
        s.threshold_revision += i;
        debug_log_record(log, &s, edit, 80000, (idle_diagnostics_t){0});
        if (i == 2 || i == DEBUG_LIMIT_SETS) {
            assert(debug_log_snapshot(log, &view));
            for (int j = 0; j < 3; ++j) {
                assert(debug_log_read(log, &view, j, &row));
                assert(debug_csv_row(&view, j, &row, 0, line, sizeof(line)) > 0);
                if (j == 1 || (!j && i == DEBUG_LIMIT_SETS)) assert(strstr(line, ",,,,100,100,"));
                else assert(strstr(line, j ? ",112,120,150," : ",110,120,150,"));
            }
        }
    }
    debug_log_destroy(log);
}

int main(void)
{
    assert(!debug_log_status(NULL).session && !debug_log_create(0, 0));
    assert(debug_log_size() >= 720 * 40 && debug_log_size() <= 29 * 1024);
    debug_export_t view;
    assert(!debug_log_snapshot(NULL, &view));
    debug_log_record(NULL, NULL, limits, 0, (idle_diagnostics_t){0});
    debug_log_destroy(NULL);
    check_csv();
    check_rollover();
    check_gaps();
    check_gap_storage();
    check_wifi();
    check_limits();
    for (unsigned session = 1; session <= 100; ++session) {
        debug_log_t *log = debug_log_create(90, session);
        assert(log && !debug_log_snapshot(log, &view));
        debug_log_destroy(log);
    }
    printf("Debug log (%zu B) verified: 24h rollover, gaps, live CSV, limits and cleanup.\n", debug_log_size());
    return 0;
}
