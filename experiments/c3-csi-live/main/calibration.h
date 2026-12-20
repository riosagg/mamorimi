/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "measurement.h"

enum {
    CAL_QUIET_SECONDS = 60, CAL_ACTIVITY_SECONDS = 60, CAL_PARTS = 3,
    CAL_PREP_SECONDS = 10, CAL_REST_SECONDS = 120
};
typedef enum {
    CAL_IDLE, CAL_EXIT, CAL_WARMUP, CAL_QUIET, CAL_CONFIRM, CAL_WAIT,
    CAL_PREP_MOVE, CAL_MOVE, CAL_PREP_CROSS, CAL_CROSS, CAL_REST, CAL_RESULT, CAL_FAILED
} calibration_phase_t;
typedef enum {
    CAL_OK, CAL_CONNECTION, CAL_CHANGED, CAL_TIMEOUT, CAL_QUALITY, CAL_NOISY
} calibration_reason_t;

// Public progress is only a snapshot. The browser does not own the timer.
typedef struct {
    uint32_t id;
    calibration_phase_t phase;
    calibration_reason_t reason;
    unsigned remaining, streak, valid, missing, longest_gap;
    unsigned eligible, detected;
    thresholds_t candidate;
    bool rest;
    uint8_t move_parts, cross_parts, quiet_breath, rest_valid, rest_hits;
} calibration_status_t;

typedef struct {
    calibration_status_t status;
    int64_t started, last;
    uint32_t revision, epoch;
    csi_mode_t mode;
    csi_profile_t profile;
    thresholds_t saved;
    unsigned quiet_peak, part_peak[CAL_PARTS], phase_missing;
    uint8_t validation_hits;
    decision_state_t decision;
    // These phases never overlap. No second recording buffer is needed.
    union {
        struct { uint16_t walk[CAL_QUIET_SECONDS], motion[CAL_QUIET_SECONDS]; } quiet;
        unsigned rest[CAL_ACTIVITY_SECONDS / 2];
    } samples;
} calibration_t;

bool calibration_active(const calibration_t *c);
bool calibration_start(calibration_t *c, uint32_t id, int64_t now,
                       const measurement_snapshot_t *s, thresholds_t current);
bool calibration_walk(calibration_t *c, uint32_t id, int64_t now, bool rest);
bool calibration_skip_rest(calibration_t *c, uint32_t id, int64_t now);
bool calibration_cancel(calibration_t *c, uint32_t id);
// Returns true for every second belonging to the trial, including its final sample.
bool calibration_tick(calibration_t *c, const measurement_snapshot_t *sample);
bool calibration_check(calibration_t *c, int64_t now, measurement_link_t link, uint32_t revision);
bool calibration_selection(const calibration_t *c, uint32_t id, unsigned signals,
                           thresholds_t current, thresholds_t *selected);
