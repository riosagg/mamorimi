/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

enum {
    CSI_BYTES = 128,
    BINS_PER_SECOND = 5,
    WALK_SECONDS = 4,
    MOTION_SECONDS = 2,
    BREATH_SECONDS = 38,
    SCORE_UNKNOWN = -1,
#if CONFIG_CSI_LIVE_IMPROVED_DETECTION
    IMPROVED_DETECTION = 1,
#else
    IMPROVED_DETECTION = 0,
#endif
};

typedef struct {
    int walk;            // Normalized amplitude deviation × 1000.
    int breath;          // Peak mean spectral power × 10^6.
    int breaths_tenths;  // Peak frequency in tenths of cycles per minute.
    int recent_walk;     // Highest walk score in the current breathing window.
    int motion;          // RMS adjacent-bin amplitude changes × 1000, over 2 seconds.
    int concentration;   // Percent of band power within two frequency steps of the peak.
    int walk_support, motion_support; // Remaining variation after removing the most extreme bin.
    unsigned isolated;   // Isolated frames identified in this second (including observe-only).
} detection_t;

typedef enum {
    SPIKE_OBSERVE, SPIKE_MEDIAN, SPIKE_CLIP, SPIKE_DROP
} spike_filter_t;

void detector_init(void);
// Replay different filters and windows on the same stream. Resets all history.
void detector_init_options(spike_filter_t filter, unsigned walk_seconds);
void detector_reset(void);
// False if the frame has no usable energy and did not enter this bin.
bool detector_add_frame(const int8_t lltf[CSI_BYTES]);
void detector_finish_bin(void);
// Always advance the walk history. Pass NULL to skip scoring an unpublished second.
void detector_finish_second(detection_t *out);
