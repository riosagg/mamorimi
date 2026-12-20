/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "measurement.h"
#include "dev_csi.h"

#include <stddef.h>

static const detection_t unknown = {
    .walk = SCORE_UNKNOWN, .motion = SCORE_UNKNOWN, .recent_walk = SCORE_UNKNOWN,
    .breath = SCORE_UNKNOWN, .breaths_tenths = SCORE_UNKNOWN,
    .concentration = SCORE_UNKNOWN, .walk_support = SCORE_UNKNOWN, .motion_support = SCORE_UNKNOWN,
};

void measurement_init(measurement_t *meter)
{
    *meter = (measurement_t){.epoch = UINT32_MAX};
    recovery_state_init(&meter->stability);
    detector_init();
}

static void add_frame(measurement_t *m, const measurement_frame_t *frame)
{
    ++m->counts.received;
    dev_csi_count(DEV_RECEIVED);
    if (!csi_selector_accept(&m->selector, m->bin, frame->profile)) {
        dev_csi_count(DEV_PROFILE_DROP);
        return;
    }
    if (!detector_add_frame(frame->lltf)) {
        dev_csi_count(DEV_INVALID);
        return;
    }
    dev_csi_count(DEV_ACCEPTED);
    ++m->counts.accepted;
    uint8_t slot = 1U << (m->bin % BINS_PER_SECOND);
    m->counts.bins |= slot;
    if (frame->profile.rate == m->selector.selected.rate) m->counts.initial_rate_bins |= slot;
    else ++m->counts.other_rate;
}

measurement_event_t measurement_step(measurement_t *m, int64_t now_us,
                                     measurement_link_t link, const measurement_frame_t *frame,
                                     measurement_snapshot_t *out)
{
    int64_t second = now_us / 1000000;
    uint32_t now_bin = (uint32_t)(now_us / MEASUREMENT_BIN_US);
    // After an extended stall none of the old bins can contribute to a
    // score. Skip the empty history in constant time, including a stale queue.
    bool expired = link.connected && now_bin > m->bin &&
                   now_bin - m->bin > BREATH_SECONDS * BINS_PER_SECOND;
    csi_mode_t mode = link.dns_active ? CSI_HOME_DNS : CSI_HOME_PING;
    if (link.direct) mode = CSI_DIRECT_PING;
    bool reset = link.epoch != m->epoch || mode != m->selector.mode || expired;
    if (reset) {
#if CONFIG_CSI_LIVE_DEV_METRICS
        if (m->epoch != UINT32_MAX) {
            unsigned reason = (link.epoch != m->epoch ? DEV_WIFI_CHANGE : 0) |
                              (mode != m->selector.mode ? DEV_MODE_CHANGE : 0) |
                              (expired ? DEV_STALE_HISTORY : 0);
            dev_csi_event(reason, &m->selector, mode, (csi_profile_t){0},
                          __builtin_popcount(m->selector.matched_bins), 0);
        }
        if (frame) dev_csi_count(DEV_STALE);
#endif
        recovery_state_restart(&m->stability);
        m->last_valid_profile = (csi_profile_t){0};
        m->epoch = link.epoch;
        m->bin = now_bin;
        csi_selector_reset(&m->selector, now_bin, mode);
        m->counts = (measurement_counts_t){0};
        detector_reset();
        m->decision = (decision_state_t){0};
        frame = NULL;
    }

    int64_t completed = -1;
    detection_t result = unknown;
    measurement_counts_t counts = {0};
#if CONFIG_CSI_LIVE_DEV_METRICS
    if (frame && !link.connected) dev_csi_count(DEV_STALE);
#endif
    if (link.connected) {
        // A queued frame can belong to the previous link or a closed bin.
        // Do not advance past other queued frames when discarding it.
        bool stale = frame && (frame->epoch != m->epoch || frame->bin < m->bin || frame->bin > now_bin);
        if (stale) dev_csi_count(DEV_STALE);
        uint32_t target = stale ? m->bin : frame ? frame->bin : now_bin;
        while (m->bin < target) {
            detector_finish_bin();
            if (++m->bin % BINS_PER_SECOND == 0) {
                completed = m->bin / BINS_PER_SECOND;
                counts = m->counts;
                m->counts = (measurement_counts_t){0};
                // Retain the walk history during catch-up, but only run the
                // frequency analysis for a second we can actually publish.
                bool publish = completed == second && second != m->stability.last_tick && counts.accepted;
                detector_finish_second(publish ? &result : NULL);
            }
            if (csi_selector_advance(&m->selector, m->bin)) {
                // A different radio profile must start a fresh score history.
                detector_reset();
                m->decision = (decision_state_t){0};
                m->counts = (measurement_counts_t){0};
                reset = true;
                completed = -1;
            }
        }
        if (frame && !stale) add_frame(m, frame);
    }

    observation_tick_t tick = observation_tick(now_us, m->stability.last_tick, link.connected, completed);
    if (tick == OBSERVATION_WAIT && !reset) return MEASUREMENT_WAIT;
    *out = (measurement_snapshot_t){
        .second = second, .published_us = now_us, .link = link, .detection = unknown,
    };
    if (tick == OBSERVATION_WAIT) return MEASUREMENT_INVALIDATED;
    if (tick == OBSERVATION_CURRENT) {
        out->counts = counts;
        out->detection = result;
        out->valid = result.walk >= 0;
    }
    if (out->valid) {
        // The selector can expire and reacquire the same stream during a gap.
        // Switching to a different radio profile needs a full warm-up.
        csi_profile_t profile = m->selector.selected;
        out->profile = profile;
        if (m->last_valid_profile.length && !csi_same_group(m->last_valid_profile, profile, mode))
            recovery_state_restart(&m->stability);
        m->last_valid_profile = profile;
    }
    // Local measurement uses monotonic time. Only automatic notifications
    // also require a synchronized wall clock.
    out->ready = recovery_measurement_step(&m->stability, second, link.connected, out->valid);
    out->stable_seconds = m->stability.stable_seconds;
    out->required_seconds = recovery_required_seconds(&m->stability);
    return MEASUREMENT_SECOND;
}

void measurement_decide(measurement_t *meter, measurement_snapshot_t *sample,
                        thresholds_t limits, uint32_t revision)
{
    sample->threshold_revision = revision;
    if (sample->calibrating) {
        meter->trial_end = sample->second;
        meter->decision = (decision_state_t){0};
        sample->signals = (detection_signals_t){0};
        return;
    }
    // Do not carry any part of the walk trial into the normal rolling windows.
    if (meter->trial_end) {
        int64_t elapsed = sample->second - meter->trial_end;
        if (elapsed < WALK_SECONDS) sample->detection.walk = SCORE_UNKNOWN;
        if (elapsed < MOTION_SECONDS) sample->detection.motion = SCORE_UNKNOWN;
        if (elapsed < BREATH_SECONDS + WALK_SECONDS - 1) {
            sample->detection.breath = sample->detection.recent_walk = SCORE_UNKNOWN;
            sample->detection.breaths_tenths = sample->detection.concentration = SCORE_UNKNOWN;
        } else meter->trial_end = 0;
    }
    sample->signals = decision_step(&meter->decision, sample->second, &sample->detection,
                                    limits, revision, decision_build_options());
}

bool measurement_validate(measurement_snapshot_t *sample, measurement_link_t current, int64_t now_us)
{
    if (current.connected && sample->link.connected && sample->link.epoch == current.epoch &&
        sample->link.direct == current.direct && sample->link.dns_active == current.dns_active &&
        now_us >= sample->published_us && now_us - sample->published_us < 2000000) return true;
    *sample = (measurement_snapshot_t){.second = sample->second, .link = current, .detection = unknown};
    return false;
}
