/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "detection_history.h"
#include "measurement_fixture.h"

#include <stdio.h>

static const thresholds_t limits = {.walk = 90, .motion = 40, .breath = 50};
static const decision_options_t options = {CONCENTRATION_PERCENT, RELEASE_PERCENT};

static void frame_tests(void)
{
    int8_t steady[CSI_BYTES] = {0}, changed[CSI_BYTES], empty[CSI_BYTES] = {0};
    for (int i = 0; i < CSI_BYTES; i += 2) steady[i] = 20;
    memcpy(changed, steady, sizeof(changed));
    changed[4] = changed[10] = changed[16] = 70;
    detection_t d;
    detector_init();
    // With only one usable frame per bin, three isolated samples are
    // three missing bins. Zero-energy frames cannot corroborate a spike.
    for (unsigned i = 0; i < 20; ++i) {
        assert(detector_add_frame(i == 12 || i == 14 || i == 16 ? changed : steady));
        assert(!detector_add_frame(empty));
        detector_finish_bin();
    }
    detector_finish_second(&d);
    assert(d.isolated == 3);
    if (IMPROVED_DETECTION) assert(d.walk == SCORE_UNKNOWN && d.motion == SCORE_UNKNOWN);
    else assert(d.walk > 0 && d.motion > 0);

    // A real step starting on the last frame of a bin must be put back
    // into that bin. Compare against its exact unfiltered average.
    int walk, motion;
    for (int i = 0; i < 2; ++i) {
        detector_init_options(i == 0 ? SPIKE_OBSERVE : SPIKE_DROP, WALK_SECONDS);
        for (int b = 0; b < 20; ++b) {
            detector_add_frame(b < 16 ? steady : changed);
            detector_add_frame(b < 15 ? steady : changed);
            detector_finish_bin();
        }
        detector_finish_second(&d);
        assert(!d.isolated && d.walk > 0 && d.motion > 0);
        if (!i) {
            walk = d.walk;
            motion = d.motion;
        } else assert(d.walk == walk && d.motion == motion);
    }
    detector_reset();
    detector_add_frame(steady);
    detector_add_frame(changed);
    detector_finish_bin();
    detector_finish_bin(); // No look-ahead across an empty bin.
    detector_add_frame(steady);
    detector_finish_bin();
    detector_finish_second(&d);
    assert(!d.isolated && d.walk < 0 && d.motion < 0 && d.concentration < 0);
}

static void threshold_tests(void)
{
    detection_t d = {.walk = 90, .motion = 40, .walk_support = 45, .motion_support = 10,
                     .breath = 50, .breaths_tenths = 150, .concentration = 90, .recent_walk = 90};
    decision_state_t state = {0};
    detection_signals_t s = decision_step(&state, 1, &d, limits, 1, options);
    assert(s.walk == SIGNAL_DETECTED && s.motion == SIGNAL_DETECTED);
    assert(s.breath_blocked && s.breath == SIGNAL_UNKNOWN);
    d.walk = 72;
    d.motion = 32;
    s = decision_step(&state, 2, &d, limits, 1, options);
    assert(s.walk == SIGNAL_DETECTED && s.motion == SIGNAL_DETECTED);
    d.walk = 71;
    s = decision_step(&state, 3, &d, limits, 1, options);
    assert(s.walk == SIGNAL_QUIET && s.motion == SIGNAL_DETECTED);
    d.walk = 90;
    s = decision_step(&state, 4, &d, limits, 2, options);
    assert(s.walk == SIGNAL_DETECTED && s.motion == SIGNAL_QUIET);
    d.walk = 89;
    assert(decision_step(&state, 6, &d, limits, 2, options).walk == SIGNAL_QUIET);

    // Repeating a high score from one isolated bin never confirms it.
    d.walk = d.motion = 500;
    d.walk_support = d.motion_support = 0;
    for (int i = 7; i <= 10; ++i) {
        s = decision_step(&state, i, &d, limits, 2, options);
        assert(s.walk == SIGNAL_UNKNOWN && s.motion == SIGNAL_UNKNOWN);
    }
    d.walk_support = 50;
    s = decision_step(&state, 11, &d, limits, 2, options);
    assert(s.walk == SIGNAL_DETECTED && s.motion == SIGNAL_UNKNOWN);
    d.walk = d.motion = SCORE_UNKNOWN;
    s = decision_step(&state, 12, &d, limits, 2, options);
    assert(s.walk == SIGNAL_UNKNOWN && s.motion == SIGNAL_UNKNOWN);
    d.walk = 89;
    assert(decision_step(&state, 13, &d, limits, 2, options).walk == SIGNAL_QUIET);

    thresholds_t minimum = {.walk = 1, .motion = 1, .breath = 1};
    assert(decision_step(&state, 14, &d, minimum, 3, options).walk == SIGNAL_DETECTED);
    d.walk = 0;
    assert(decision_step(&state, 15, &d, minimum, 3, options).walk == SIGNAL_QUIET);
}

static void peak_tests(void)
{
    decision_state_t state = {0};
    detection_t d = {.breath = 63, .breaths_tenths = 150, .concentration = 17};
    assert(decision_step(&state, 1, &d, limits, 1, options).breath == SIGNAL_QUIET);
    d.concentration = CONCENTRATION_PERCENT;
    for (int i = 2; i <= 5; ++i) {
        d.breaths_tenths = 150 + (i % 2) * 12;
        assert(decision_step(&state, i, &d, limits, 1, options).breath == SIGNAL_UNKNOWN);
    }
    d.breaths_tenths = 168; // six above the last reading but 18 above the original peak.
    for (int i = 6; i <= 9; ++i)
        assert(decision_step(&state, i, &d, limits, 1, options).breath == SIGNAL_UNKNOWN);
    assert(decision_step(&state, 10, &d, limits, 1, options).breath == SIGNAL_DETECTED);
    d.breath = 40;
    assert(decision_step(&state, 11, &d, limits, 1, options).breath == SIGNAL_DETECTED);
    d.breath = 39;
    assert(decision_step(&state, 12, &d, limits, 1, options).breath == SIGNAL_QUIET);
    d.breath = 63;
    for (int i = 13; i <= 30; ++i) {
        d.recent_walk = i == 17 ? 90 : i == 21 ? SCORE_UNKNOWN : 0;
        d.breaths_tenths = i == 29 ? 84 : 150;
        assert(decision_step(&state, i, &d, limits, i < 25 ? 1 : 2, options).breath == SIGNAL_UNKNOWN);
    }
}

static void episode_tests(void)
{
    decision_state_t state = {0};
    notification_config_t config = {.enabled = 1, .signals = DETECT_MOTION, .motion_count = 2};
    notification_rules_t rules = {0};
    detection_history_t history = {0};
    int scores[] = {41, 39, 42, 32, -1, 41, 31, 42};
    for (int i = 0; i < 8; ++i) {
        detection_t d = {.motion = scores[i], .motion_support = 15};
        detection_signals_t s = decision_step(&state, i + 1, &d, limits, 1, options);
        notification_result_t event = notification_rules_step(&rules, &config, 100 + i, i + 1,
                                                               s.walk, s.breath, s.motion, false);
        assert(event.match == (i == 7));
        detection_history_record(&history, i + 1, true, s.walk, s.motion, s.breath);
        detection_summary_t summary;
        detection_history_read(&history, i + 1, &summary);
        assert(summary.count[1] == rules.counts.motion && summary.count[1] == 1 + (i == 7));
    }
    assert(rules.counts.motion_valid == 7 && rules.counts.quiet == 1);
}

static void pipeline_tests(void)
{
    measurement_t meter;
    measurement_link_t link = {.connected = true, .has_ip = true, .epoch = 1};
    start_measurement(&meter, link);
    measurement_snapshot_t sample = {.second = 1, .link = link,
        .detection = {.walk = 100, .motion = 40, .motion_support = 11, .breath = 55, .concentration = 20}};
    measurement_decide(&meter, &sample, limits, 1);
    assert(sample.signals.motion == SIGNAL_DETECTED);
#if CONFIG_CSI_LIVE_IMPROVED_DETECTION
    assert(sample.signals.walk == SIGNAL_UNKNOWN && sample.signals.breath == SIGNAL_QUIET);
#else
    assert(sample.signals.walk == SIGNAL_DETECTED && sample.signals.breath == SIGNAL_DETECTED);
#endif
    ++link.epoch;
    assert(!measurement_validate(&sample, link, 100));
    assert(sample.signals.motion == SIGNAL_UNKNOWN);
    assert(measurement_step(&meter, 100, link, NULL, &sample) == MEASUREMENT_INVALIDATED);
    assert(!meter.decision.revision && sample.signals.walk == SIGNAL_UNKNOWN);
}

int main(void)
{
    frame_tests();
    threshold_tests();
    peak_tests();
    episode_tests();
    pipeline_tests();
    puts("Confirmed detections verified: hysteresis, peak drift, gaps, setting/link resets and episode counts.");
}
