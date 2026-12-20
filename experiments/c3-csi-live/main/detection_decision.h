/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "detector.h"
#include "notification_rules.h"

enum { WALK_LIMIT_MAX = 3000, MOTION_LIMIT_MAX = 3000, BREATH_LIMIT_MAX = 1000000 };

// Also the on-flash thresholds_v2 layout. Keep the original member order.
typedef struct {
    unsigned walk, breath, motion;
} thresholds_t;

typedef struct {
    notification_signal_t walk, motion, breath;
    bool breath_blocked;
} detection_signals_t;

typedef struct {
    // Zero disables the corresponding experiment for baseline and partial replays.
    unsigned concentration_percent, release_percent;
} decision_options_t;

typedef enum { INACTIVE, CANDIDATE, CONFIRMED, RELEASING } decision_phase_t;
typedef struct {
    int64_t second, peak_since;
    uint32_t revision;
    int peak;
    decision_phase_t walk, motion, breath;
} decision_state_t;

enum { CONCENTRATION_PERCENT = 60, RELEASE_PERCENT = 80 };

// Test candidates with exactly the same confirmation rules as saved thresholds.
static inline decision_options_t decision_build_options(void)
{
    if (IMPROVED_DETECTION) return (decision_options_t){CONCENTRATION_PERCENT, RELEASE_PERCENT};
    return (decision_options_t){0};
}

// Highest threshold this sample can confirm without relying on an earlier event.
int decision_onset_limit(const detection_t *d, bool crossing, decision_options_t options);

// One call per published second. All consumers share the returned decisions.
detection_signals_t decision_step(decision_state_t *state, int64_t second, const detection_t *scores,
                                  thresholds_t limits, uint32_t revision, decision_options_t options);
