/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "notification_rules.h"

enum {
    HISTORY_SECONDS = 6 * 60 * 60,
    HISTORY_SIGNALS = 3,
    HISTORY_WORD_BITS = 32,
    // The oldest and newest partial words must not share a slot.
    HISTORY_WORDS = (HISTORY_SECONDS + HISTORY_WORD_BITS - 1) / HISTORY_WORD_BITS + 1,
};

typedef struct {
    uint16_t count[HISTORY_SIGNALS], minutes_ago[HISTORY_SIGNALS];
    unsigned complete; // Detector flags with valid observations throughout the window.
} detection_summary_t;

typedef struct {
    // One bit at the most recent detected second of each distinct episode.
    uint32_t episode_ends[HISTORY_WORDS][HISTORY_SIGNALS];
    unsigned active;
    int64_t next_second, valid_since_plus_one[HISTORY_SIGNALS], last_detected_plus_one[HISTORY_SIGNALS];
} detection_history_t;

void detection_history_record(detection_history_t *history, int64_t second, bool connected,
                              notification_signal_t walk, notification_signal_t motion, notification_signal_t breath);
void detection_history_read(const detection_history_t *history, int64_t second, detection_summary_t *summary);
