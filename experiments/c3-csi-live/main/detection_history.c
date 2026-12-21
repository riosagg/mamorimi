/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "detection_history.h"

#include <string.h>

void detection_history_record(detection_history_t *history, int64_t second, bool connected,
                              notification_signal_t walk, notification_signal_t motion, notification_signal_t breath)
{
    if (second < history->next_second) return; // One observation per monotonic second.
    int64_t word = second / HISTORY_WORD_BITS;
    if (history->next_second) {
        if (second > history->next_second)
            memset(history->valid_since_plus_one, 0, sizeof(history->valid_since_plus_one));
        int64_t previous_word = (history->next_second - 1) / HISTORY_WORD_BITS;
        if (word - previous_word >= HISTORY_WORDS) {
            memset(history->episode_ends, 0, sizeof(history->episode_ends));
        } else {
            for (int64_t w = previous_word + 1; w <= word; ++w)
                memset(history->episode_ends[w % HISTORY_WORDS], 0, sizeof(history->episode_ends[0]));
        }
    }
    history->next_second = second + 1;
    const notification_signal_t signals[] = {walk, motion, breath};
    uint32_t bit = UINT32_C(1) << (second % HISTORY_WORD_BITS);
    for (unsigned i = 0; i < HISTORY_SIGNALS; ++i) {
        unsigned flag = 1U << i;
        int64_t previous = history->last_detected_plus_one[i] - 1;
        if (second - previous >= HISTORY_SECONDS)
            history->last_detected_plus_one[i] = 0;
        if (!connected || signals[i] == SIGNAL_UNKNOWN) {
            history->valid_since_plus_one[i] = 0;
            continue; // Missing data does not establish a new episode.
        }
        if (!history->valid_since_plus_one[i]) history->valid_since_plus_one[i] = second + 1;
        if (signals[i] == SIGNAL_DETECTED) {
            if ((history->active & flag) && history->last_detected_plus_one[i]) {
                // Move the marker as the same episode continues.
                unsigned slot = (unsigned)((previous / HISTORY_WORD_BITS) % HISTORY_WORDS);
                history->episode_ends[slot][i] &= ~(UINT32_C(1) << (previous % HISTORY_WORD_BITS));
            }
            history->episode_ends[word % HISTORY_WORDS][i] |= bit;
            history->last_detected_plus_one[i] = second + 1;
            history->active |= flag;
        } else {
            history->active &= ~flag;
        }
    }
}

void detection_history_read(const detection_history_t *history, int64_t second, detection_summary_t *summary)
{
    *summary = (detection_summary_t){0};
    if (!history->next_second) return;
    int64_t last = history->next_second - 1;
    if (second < last) second = last; // Sampling may advance while the caller takes the lock.
    int64_t first = second - HISTORY_SECONDS + 1;
    if (first > last) return;
    if (first < 0) first = 0;
    for (unsigned i = 0; i < HISTORY_SIGNALS; ++i) {
        int64_t since = history->valid_since_plus_one[i];
        if (second - last <= 1 && since && last - (since - 1) >= HISTORY_SECONDS - 1)
            summary->complete |= 1U << i;
        int64_t detected = history->last_detected_plus_one[i] - 1;
        if (detected >= first) summary->minutes_ago[i] = (uint16_t)((second - detected) / 60);
    }

    int64_t first_word = first / HISTORY_WORD_BITS, last_word = last / HISTORY_WORD_BITS;
    for (int64_t w = first_word; w <= last_word; ++w) {
        uint32_t mask = UINT32_MAX;
        if (w == first_word) mask &= UINT32_MAX << (first % HISTORY_WORD_BITS);
        if (w == last_word) mask &= UINT32_MAX >> (HISTORY_WORD_BITS - 1 - last % HISTORY_WORD_BITS);
        const uint32_t *ends = history->episode_ends[w % HISTORY_WORDS];
        for (unsigned i = 0; i < HISTORY_SIGNALS; ++i)
            summary->count[i] += __builtin_popcount(ends[i] & mask);
    }
}
