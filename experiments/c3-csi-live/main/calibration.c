/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "calibration.h"

enum {
    MAX_SECONDS = 1200, CONFIRM_SECONDS = 30, WARMUP_SECONDS = 30,
    PART_SECONDS = CAL_ACTIVITY_SECONDS / CAL_PARTS,
    CLEAN_BREATH = BREATH_SECONDS + WALK_SECONDS - 1,
    MIN_QUIET_BREATH = 40, MIN_REST_VALID = 48, REST_HITS_PER_HALF = 10
};
_Static_assert(CAL_PARTS == 3 && CAL_ACTIVITY_SECONDS % CAL_PARTS == 0, "Three equal activity periods");
_Static_assert(CAL_REST_SECONDS - CAL_ACTIVITY_SECONDS >= CLEAN_BREATH, "Clear movement before rest");
_Static_assert(sizeof(calibration_t) <= 512, "Calibration RAM budget");

static csi_mode_t mode_of(measurement_link_t link)
{
    if (link.direct) return CSI_DIRECT_PING;
    return link.dns_active ? CSI_HOME_DNS : CSI_HOME_PING;
}

static void enter(calibration_status_t *s, calibration_phase_t phase, unsigned seconds)
{
    s->phase = phase;
    s->remaining = seconds;
    s->streak = 0;
}

static void fail(calibration_t *c, calibration_reason_t reason)
{
    enter(&c->status, CAL_FAILED, 0);
    c->status.reason = reason;
    c->status.detected = 0;
    c->status.candidate = (thresholds_t){0};
}

bool calibration_active(const calibration_t *c)
{
    return c->status.phase >= CAL_EXIT && c->status.phase <= CAL_REST;
}

bool calibration_start(calibration_t *c, uint32_t id, int64_t now,
                       const measurement_snapshot_t *s, thresholds_t current)
{
    if (c->status.phase != CAL_IDLE || !id || !s->link.connected || !s->valid ||
        !s->profile.length || s->detection.walk < 0 || s->detection.motion < 0 ||
        !s->threshold_revision) return false;
    *c = (calibration_t){
        .status = {.id = id, .candidate = current}, .started = now, .last = now,
        .revision = s->threshold_revision, .epoch = s->link.epoch, .mode = mode_of(s->link),
        .profile = s->profile, .saved = current,
    };
    enter(&c->status, CAL_EXIT, 30);
    return true;
}

bool calibration_check(calibration_t *c, int64_t now, measurement_link_t link, uint32_t revision)
{
    if (!calibration_active(c) && c->status.phase != CAL_RESULT) return false;
    if (now - c->started >= MAX_SECONDS ||
        (c->status.phase == CAL_WAIT && now - c->last >= c->status.remaining))
        fail(c, CAL_TIMEOUT);
    else if (!link.connected || link.epoch != c->epoch || mode_of(link) != c->mode)
        fail(c, CAL_CONNECTION);
    else if (revision != c->revision)
        fail(c, CAL_CHANGED);
    else {
        if (c->status.phase == CAL_RESULT)
            c->status.remaining = MAX_SECONDS - (now - c->started);
        return true;
    }
    return false;
}

bool calibration_walk(calibration_t *c, uint32_t id, int64_t now, bool rest)
{
    if (!id || id != c->status.id || c->status.phase != CAL_WAIT ||
        now - c->last >= c->status.remaining || now - c->started >= MAX_SECONDS) return false;
    c->last = now;
    c->status.rest = rest;
    enter(&c->status, CAL_PREP_MOVE, CAL_PREP_SECONDS);
    return true;
}

static void finish(calibration_t *c, int64_t now)
{
    calibration_status_t *s = &c->status;
    if (!(s->detected & DETECT_WALK)) s->candidate.walk = c->saved.walk;
    if (!(s->detected & DETECT_MOTION)) s->candidate.motion = c->saved.motion;
    if (!(s->detected & DETECT_BREATH)) s->candidate.breath = c->saved.breath;
    enter(s, CAL_RESULT, MAX_SECONDS - (now - c->started));
}

bool calibration_skip_rest(calibration_t *c, uint32_t id, int64_t now)
{
    if (!id || id != c->status.id || c->status.phase != CAL_REST ||
        now - c->started >= MAX_SECONDS) return false;
    c->status.rest = false;
    c->status.rest_valid = c->status.rest_hits = 0;
    finish(c, now);
    return true;
}

bool calibration_cancel(calibration_t *c, uint32_t id)
{
    if (!id || id != c->status.id) return false;
    *c = (calibration_t){0};
    return true;
}

// Bounded insertion sort. The quiet samples are no longer needed after the fit.
static unsigned median(uint16_t *values, unsigned n)
{
    for (unsigned i = 1; i < n; ++i) {
        uint16_t x = values[i];
        unsigned j = i;
        while (j && values[j - 1] > x) {
            values[j] = values[j - 1];
            --j;
        }
        values[j] = x;
    }
    return (values[(n - 1) / 2] + values[n / 2] + 1) / 2;
}

static bool fit(uint16_t *values, unsigned n, unsigned maximum, unsigned *limit)
{
    unsigned center = median(values, n);
    unsigned peak = values[n - 1];
    if (peak >= maximum) return false;
    uint16_t deviations[CAL_QUIET_SECONDS];
    for (unsigned i = 0; i < n; ++i)
        deviations[i] = values[i] > center ? values[i] - center : center - values[i];
    // Provisional guard against ambient variation. Repeated large excursions
    // suggest the user should remeasure, not silently reduce sensitivity.
    unsigned margin = 6 * median(deviations, n);
    if (margin < (center + 3) / 4) margin = (center + 3) / 4;
    unsigned edge = center + margin;
    unsigned excursions = 0;
    for (unsigned i = 0; i < n; ++i) excursions += values[i] > edge;
    if (excursions > 3 || edge > maximum) return false;
    *limit = peak >= edge ? peak + 1 : edge;
    return true;
}

static void quiet_complete(calibration_t *c)
{
    calibration_status_t *s = &c->status;
    if (s->valid < 57) {
        fail(c, CAL_QUALITY);
        return;
    }
    if (fit(c->samples.quiet.walk, s->valid, WALK_LIMIT_MAX, &s->candidate.walk)) s->eligible |= DETECT_WALK;
    if (fit(c->samples.quiet.motion, s->valid, MOTION_LIMIT_MAX, &s->candidate.motion)) s->eligible |= DETECT_MOTION;
    if (!s->eligible) {
        fail(c, CAL_NOISY);
        return;
    }
    // The quiet peak includes aperiodic interference. Do not lower the
    // threshold into that noise even when the room looks quiet right now.
    unsigned floor = c->quiet_peak + c->quiet_peak / 4 + 1;
    if (s->quiet_breath >= MIN_QUIET_BREATH && floor <= BREATH_LIMIT_MAX) {
        s->eligible |= DETECT_BREATH;
        s->candidate.breath = floor;
    }
    enter(s, CAL_CONFIRM, 45);
}

static void record_quiet(calibration_t *c, const detection_t *d)
{
    calibration_status_t *s = &c->status;
    if (!d) {
        ++s->missing;
        return;
    }
    c->samples.quiet.walk[s->valid] = d->walk > WALK_LIMIT_MAX ? WALK_LIMIT_MAX : d->walk;
    c->samples.quiet.motion[s->valid] = d->motion > MOTION_LIMIT_MAX ? MOTION_LIMIT_MAX : d->motion;
    ++s->valid;
    // The first spectrum can still contain the person's departure.
    if (WARMUP_SECONDS + CAL_QUIET_SECONDS - s->remaining < CLEAN_BREATH ||
        d->breath < 0 || d->recent_walk < 0) return;
    if ((unsigned)d->breath > c->quiet_peak) c->quiet_peak = d->breath;
    if ((unsigned)d->recent_walk < c->saved.walk) ++s->quiet_breath;
}

static void begin_activity(calibration_t *c, calibration_phase_t phase)
{
    c->phase_missing = 0;
    for (unsigned i = 0; i < CAL_PARTS; ++i) c->part_peak[i] = 0;
    enter(&c->status, phase, CAL_ACTIVITY_SECONDS);
}

// Fit inside the observed gap, without making an already suitable setting
// change on every test. Only peaks supported by independent bins count.
static unsigned between(unsigned floor, unsigned ceiling, unsigned current)
{
    return current >= floor && current <= ceiling ? current : floor + (ceiling - floor) / 2;
}

static void activity(calibration_t *c, const detection_t *d)
{
    calibration_status_t *s = &c->status;
    bool cross = s->phase == CAL_CROSS;
    unsigned flag = cross ? DETECT_WALK : DETECT_MOTION;
    unsigned *limit = cross ? &s->candidate.walk : &s->candidate.motion;
    uint8_t *parts = cross ? &s->cross_parts : &s->move_parts;
    unsigned index = CAL_ACTIVITY_SECONDS - s->remaining - 1;
    unsigned part = index / PART_SECONDS;
    if (!d) {
        ++s->missing;
        if (++s->streak > s->longest_gap) s->longest_gap = s->streak;
        if (++c->phase_missing > 3) {
            fail(c, CAL_QUALITY);
            return;
        }
    } else {
        ++s->valid;
        s->streak = 0;
        // The entire 4 s window must start in this block. Leave one
        // extra second between blocks for a change spanning the boundary.
        unsigned ignore = WALK_SECONDS - 1 + (part != 0);
        if ((s->eligible & flag) && index % PART_SECONDS >= ignore) {
            int value = decision_onset_limit(d, cross, decision_build_options());
            if (value >= (int)*limit && value > (int)c->part_peak[part]) {
                if (!c->part_peak[part]) ++*parts;
                unsigned maximum = cross ? WALK_LIMIT_MAX : MOTION_LIMIT_MAX;
                c->part_peak[part] = (unsigned)value > maximum ? maximum : (unsigned)value;
            }
        }
    }
    if (s->remaining) return;
    if (*parts >= 2) {
        // The median of the three supported peaks is reproducible in at
        // least two periods. One large spike cannot set the threshold.
        uint16_t peaks[CAL_PARTS];
        for (unsigned i = 0; i < CAL_PARTS; ++i) peaks[i] = c->part_peak[i];
        unsigned current = cross ? c->saved.walk : c->saved.motion;
        *limit = between(*limit, median(peaks, CAL_PARTS), current);
        s->detected |= flag;
    }
    if (!cross) enter(s, CAL_PREP_CROSS, CAL_PREP_SECONDS);
    else if (s->rest) enter(s, CAL_REST, CAL_REST_SECONDS);
    else finish(c, c->last);
}

static unsigned sustained_level(unsigned *values)
{
    // Tenth highest score in the training half. Zeros include blocked,
    // missing and non-periodic samples. Only the top ten need sorting.
    for (unsigned i = 0; i < REST_HITS_PER_HALF; ++i) {
        for (unsigned j = i + 1; j < CAL_ACTIVITY_SECONDS / 2; ++j) {
            if (values[j] <= values[i]) continue;
            unsigned tmp = values[i];
            values[i] = values[j];
            values[j] = tmp;
        }
    }
    return values[REST_HITS_PER_HALF - 1];
}

static void rest(calibration_t *c, const detection_t *d)
{
    calibration_status_t *s = &c->status;
    // One minute to sit down and flush both the 38 s spectrum and
    // the overlapping crossing history, then one minute of comparison.
    if (s->remaining >= CAL_ACTIVITY_SECONDS) return;
    const unsigned half = CAL_ACTIVITY_SECONDS / 2;
    const unsigned index = CAL_ACTIVITY_SECONDS - s->remaining - 1;
    if (index < half) c->samples.rest[index] = 0;
    thresholds_t limits = s->candidate;
    // The breathing recommendation must also work if crossing is unchecked.
    if (!(s->detected & DETECT_WALK) || limits.walk > c->saved.walk)
        limits.walk = c->saved.walk;
    if (d && d->breath >= 0 && d->recent_walk >= 0 && d->concentration >= 0 &&
        d->breaths_tenths >= 0 && (unsigned)d->recent_walk < limits.walk) {
        ++s->rest_valid;
        decision_options_t options = decision_build_options();
        options.concentration_percent = CONCENTRATION_PERCENT;
        detection_signals_t signals = decision_step(&c->decision, c->last, d, limits, c->revision, options);
        if ((s->eligible & DETECT_BREATH) && signals.breath == SIGNAL_DETECTED &&
            (unsigned)d->breath >= limits.breath) {
            ++s->rest_hits;
            if (index < half)
                c->samples.rest[index] = (unsigned)d->breath > BREATH_LIMIT_MAX ? BREATH_LIMIT_MAX : (unsigned)d->breath;
            else ++c->validation_hits;
        }
    }
    if (s->remaining == half) {
        // Test the actual proposed threshold from a fresh decision state
        // in the second half. A single short peak must not approve it.
        unsigned level = sustained_level(c->samples.rest);
        if (level) s->candidate.breath = between(limits.breath, level, c->saved.breath);
        c->decision = (decision_state_t){0};
    }
    if (s->remaining) return;
    if (s->rest_valid < MIN_REST_VALID) s->eligible &= ~DETECT_BREATH;
    if ((s->eligible & DETECT_BREATH) && s->rest_hits - c->validation_hits >= REST_HITS_PER_HALF &&
        c->validation_hits >= REST_HITS_PER_HALF) s->detected |= DETECT_BREATH;
    finish(c, c->last);
}

static void step(calibration_t *c, const detection_t *d)
{
    calibration_status_t *s = &c->status;
    --s->remaining;
    switch (s->phase) {
    case CAL_EXIT:
        if (!s->remaining) enter(s, CAL_WARMUP, WARMUP_SECONDS);
        break;
    case CAL_WARMUP:
        if (!s->remaining) enter(s, CAL_QUIET, CAL_QUIET_SECONDS);
        break;
    case CAL_QUIET:
        record_quiet(c, d);
        if (!s->remaining) quiet_complete(c);
        break;
    case CAL_CONFIRM:
        s->streak = d ? s->streak + 1 : 0;
        if (s->streak == CONFIRM_SECONDS) enter(s, CAL_WAIT, 600);
        else if (!s->remaining) fail(c, CAL_QUALITY);
        break;
    case CAL_WAIT:
        if (!s->remaining) fail(c, CAL_TIMEOUT);
        break;
    case CAL_PREP_MOVE:
        if (!s->remaining) begin_activity(c, CAL_MOVE);
        break;
    case CAL_PREP_CROSS:
        if (!s->remaining) begin_activity(c, CAL_CROSS);
        break;
    case CAL_MOVE:
    case CAL_CROSS:
        activity(c, d);
        break;
    case CAL_REST:
        rest(c, d);
        break;
    default:
        break;
    }
}

bool calibration_tick(calibration_t *c, const measurement_snapshot_t *sample)
{
    bool active = calibration_active(c);
    if (!calibration_check(c, sample->second, sample->link, sample->threshold_revision)) return active;
    if (sample->profile.length && !csi_same_group(c->profile, sample->profile, c->mode)) {
        fail(c, CAL_CONNECTION);
        return active;
    }
    bool valid = sample->valid && sample->detection.walk >= 0 && sample->detection.motion >= 0;
    // Advance exactly once per elapsed second, even if publication skipped an interval.
    while (calibration_active(c) && c->last < sample->second) {
        ++c->last;
        step(c, c->last == sample->second && valid ? &sample->detection : NULL);
    }
    return active;
}

bool calibration_selection(const calibration_t *c, uint32_t id, unsigned signals,
                           thresholds_t current, thresholds_t *selected)
{
    if (!id || c->status.id != id || c->status.phase != CAL_RESULT ||
        !signals || (signals & ~c->status.detected)) return false;
    *selected = current;
    if (signals & DETECT_BREATH) selected->breath = c->status.candidate.breath;
    if (signals & DETECT_WALK) selected->walk = c->status.candidate.walk;
    if (signals & DETECT_MOTION) selected->motion = c->status.candidate.motion;
    return true;
}
