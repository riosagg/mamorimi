/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "detection_decision.h"

#include <stdlib.h>

enum { PEAK_SECONDS = 4, PEAK_TOLERANCE = 12 }; // 0.02 Hz in tenths of cycles/minute.

static bool active(decision_phase_t phase)
{
    return phase == CONFIRMED || phase == RELEASING;
}

static notification_signal_t decide(decision_phase_t *phase, int score, unsigned limit,
                                    unsigned release_percent, bool supported)
{
    if (score < 0) {
        *phase = INACTIVE;
        return SIGNAL_UNKNOWN;
    }
    if ((unsigned)score >= limit) {
        if (supported || active(*phase)) {
            *phase = CONFIRMED;
            return SIGNAL_DETECTED;
        }
        *phase = CANDIDATE;
        return SIGNAL_UNKNOWN;
    }
    // A dip into the hysteresis band does not split an episode. Once
    // below the release level, quiet starts immediately, even for limit=1.
    if (active(*phase) && release_percent &&
        (unsigned)score >= (limit * release_percent + 99) / 100) {
        *phase = RELEASING;
        return SIGNAL_DETECTED;
    }
    *phase = INACTIVE;
    return SIGNAL_QUIET;
}

static notification_signal_t periodic(decision_state_t *s, const detection_t *d, unsigned limit,
                                      decision_options_t options, bool blocked)
{
    if (blocked || d->recent_walk < 0 || d->breath < 0) {
        s->breath = INACTIVE;
        return SIGNAL_UNKNOWN;
    }
    if (!options.concentration_percent)
        return decide(&s->breath, d->breath, limit, options.release_percent, true);

    if (d->concentration < 0 || d->breaths_tenths < 0) {
        s->breath = INACTIVE;
        return SIGNAL_UNKNOWN;
    }
    if ((unsigned)d->concentration < options.concentration_percent) {
        s->breath = INACTIVE;
        return SIGNAL_QUIET;
    }
    // Consecutive spectra share 37 seconds. Keep a fixed reference for
    // four seconds so a wandering peak cannot pass via small one-second steps.
    if (s->breath == INACTIVE || abs(d->breaths_tenths - s->peak) > PEAK_TOLERANCE) {
        s->breath = INACTIVE;
        s->peak_since = s->second;
        s->peak = d->breaths_tenths;
    }
    bool stable = s->second - s->peak_since >= PEAK_SECONDS;
    if (stable) {
        s->peak = d->breaths_tenths;
        s->peak_since = s->second;
    }
    return decide(&s->breath, d->breath, limit, options.release_percent, stable);
}

int decision_onset_limit(const detection_t *d, bool crossing, decision_options_t options)
{
    int score = crossing ? d->walk : d->motion;
    if (!options.release_percent || score < 0) return score;
    int support = crossing ? d->walk_support * 2 : d->motion_support * 4;
    return score < support ? score : support;
}

detection_signals_t decision_step(decision_state_t *s, int64_t second, const detection_t *d,
                                  thresholds_t limits, uint32_t revision, decision_options_t options)
{
    if (s->revision != revision || second != s->second + 1)
        *s = (decision_state_t){.revision = revision};
    s->second = second;
    // Motion measures adjacent differences, walk measures dispersion.
    // Require separate evidence in the original bins, never two overlapping scores.
    bool walk_supported = decision_onset_limit(d, true, options) >= (int)limits.walk;
    bool motion_supported = decision_onset_limit(d, false, options) >= (int)limits.motion;
    bool blocked = d->breath >= 0 && d->recent_walk >= (int)limits.walk;
    return (detection_signals_t){
        .walk = decide(&s->walk, d->walk, limits.walk, options.release_percent, walk_supported),
        .motion = decide(&s->motion, d->motion, limits.motion, options.release_percent, motion_supported),
        .breath = periodic(s, d, limits.breath, options, blocked),
        .breath_blocked = blocked,
    };
}
