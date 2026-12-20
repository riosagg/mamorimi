/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "csi_selector.h"
#include "detection_decision.h"
#include "recovery_state.h"

enum { MEASUREMENT_BIN_US = 1000000 / BINS_PER_SECOND };

typedef struct {
    uint32_t epoch, bin;
    csi_profile_t profile;
    int8_t lltf[CSI_BYTES];
} measurement_frame_t;

typedef struct {
    uint32_t epoch;
    bool has_ip, connected, direct, dns_eligible, dns_active;
    uint32_t dns_sent, dns_replies;
} measurement_link_t;

typedef struct {
    unsigned received, accepted, other_rate;
    uint8_t bins, initial_rate_bins;
} measurement_counts_t;

// One immutable result for all readers. A valid score may still be warming
// up. Missing data never represents an observation of a quiet room.
typedef struct {
    int64_t second, published_us, processing_us;
    measurement_link_t link;
    csi_profile_t profile;
    measurement_counts_t counts;
    detection_t detection;
    detection_signals_t signals;
    uint32_t threshold_revision;
    unsigned stable_seconds, required_seconds;
    bool valid, ready, calibrating;
} measurement_snapshot_t;

// The capture task is the sole owner of the selector and detector history.
typedef struct {
    uint32_t epoch, bin;
    csi_selector_t selector;
    csi_profile_t last_valid_profile;
    measurement_counts_t counts;
    recovery_state_t stability;
    decision_state_t decision;
    int64_t trial_end;
} measurement_t;

typedef enum {
    MEASUREMENT_WAIT,         // No new result.
    MEASUREMENT_INVALIDATED,  // Clear the previous result immediately.
    MEASUREMENT_SECOND,       // Account for this second exactly once.
} measurement_event_t;

void measurement_init(measurement_t *meter);
// Pass NULL on a receive timeout. Time always advances, even without a viewer.
measurement_event_t measurement_step(measurement_t *meter, int64_t now_us,
                                     measurement_link_t link, const measurement_frame_t *frame,
                                     measurement_snapshot_t *out);
// Called once for MEASUREMENT_SECOND before publishing the snapshot.
void measurement_decide(measurement_t *meter, measurement_snapshot_t *sample,
                        thresholds_t limits, uint32_t revision);
// Discard stale data from a reader's private copy. Keep the current link state.
bool measurement_validate(measurement_snapshot_t *sample, measurement_link_t current, int64_t now_us);
