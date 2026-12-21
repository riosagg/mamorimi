/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "detector.h"
#include "breath_math.h"

#include <math.h>
#include <string.h>

enum {
    TONES = 17,
    MOTION_BINS = MOTION_SECONDS * BINS_PER_SECOND,
    BREATH_BINS = BREATH_SECONDS * BINS_PER_SECOND,
    FREQUENCIES = 29,
    AMP_SCALE = 4096,
};

static const uint8_t tones[TONES] = {2, 5, 8, 11, 14, 18, 21, 24, 38, 41, 44, 47, 51, 54, 57, 60, 63};
static float hann[BREATH_BINS];
static float hann_sum;
static float goertzel[FREQUENCIES];
static float residual[BREATH_BINS]; // Shared scratch, owned by the detector task.
static unsigned walk_bins;
static spike_filter_t spike_filter;

// A candidate stays in its original 200 ms bin. At most one frame is
// undecided, and we never wait for a packet in the Wi-Fi callback.
typedef struct {
    uint16_t reference[TONES], candidate[TONES];
    uint32_t prior_sums[TONES];
    unsigned prior_frames;
    uint64_t jump;
    bool have_reference, previous_bin;
} frame_filter_t;

static struct {
    uint16_t amplitudes[BREATH_BINS][TONES];
    bool valid[BREATH_BINS];
    unsigned next;
    unsigned length;
    unsigned frames;
    uint32_t sums[TONES];
    frame_filter_t filter;
    unsigned isolated;
    int walk_history[BREATH_SECONDS];
    unsigned walk_next;
} samples;

static float frequency(unsigned index)
{
    return 0.14f + 0.01f * index;
}

void detector_init(void)
{
    detector_init_options(IMPROVED_DETECTION ? SPIKE_DROP : SPIKE_OBSERVE, WALK_SECONDS);
}

void detector_init_options(spike_filter_t filter, unsigned walk_seconds)
{
    spike_filter = filter;
    walk_bins = (walk_seconds >= 2 && walk_seconds <= WALK_SECONDS ? walk_seconds : WALK_SECONDS) * BINS_PER_SECOND;
    const float tau = 6.28318530718f;
    hann_sum = 0.0f;
    for (unsigned i = 0; i < BREATH_BINS; ++i) {
        hann[i] = 0.5f - 0.5f * cosf(tau * i / (BREATH_BINS - 1));
        hann_sum += hann[i];
    }
    for (unsigned i = 0; i < FREQUENCIES; ++i) {
        goertzel[i] = 2.0f * cosf(tau * frequency(i) / BINS_PER_SECOND);
    }
    detector_reset();
}

void detector_reset(void)
{
    memset(&samples, 0, sizeof(samples));
    for (unsigned i = 0; i < BREATH_SECONDS; ++i) {
        samples.walk_history[i] = SCORE_UNKNOWN;
    }
}

static unsigned amplitude_squared(const int8_t *iq, unsigned tone)
{
    int i = iq[2 * tone];
    int q = iq[2 * tone + 1];
    return i * i + q * q;
}

static uint64_t distance_squared(const uint16_t a[TONES], const uint16_t b[TONES])
{
    uint64_t sum = 0;
    for (unsigned i = 0; i < TONES; ++i) {
        int delta = (int)a[i] - b[i];
        sum += (unsigned)(delta * delta);
    }
    return sum;
}

static void accumulate(const uint16_t values[TONES], bool previous_bin)
{
    if (previous_bin) {
        unsigned slot = (samples.next + BREATH_BINS - 1) % BREATH_BINS;
        for (unsigned i = 0; i < TONES; ++i)
            samples.amplitudes[slot][i] = (samples.filter.prior_sums[i] + values[i]) /
                                         (samples.filter.prior_frames + 1);
        samples.valid[slot] = true;
    } else {
        for (unsigned i = 0; i < TONES; ++i) samples.sums[i] += values[i];
        ++samples.frames;
    }
}

static void filter_frame(const uint16_t values[TONES])
{
    frame_filter_t *f = &samples.filter;
    if (f->jump) {
        // The two neighbours must agree to within 1/4 of the excursion
        // (squared distance). A sustained step is admitted in full.
        bool isolated = distance_squared(f->reference, values) <= f->jump / 16;
        if (isolated) {
            ++samples.isolated;
            if (spike_filter == SPIKE_MEDIAN || spike_filter == SPIKE_CLIP) {
                int margin = spike_filter == SPIKE_CLIP ? AMP_SCALE / 32 : 0;
                for (unsigned i = 0; i < TONES; ++i) {
                    int a = f->reference[i], b = values[i];
                    int low = (a < b ? a : b) - margin, high = (a > b ? a : b) + margin;
                    if (f->candidate[i] < low) f->candidate[i] = low;
                    if (f->candidate[i] > high) f->candidate[i] = high;
                }
            }
        }
        if (spike_filter != SPIKE_OBSERVE && (!isolated || spike_filter != SPIKE_DROP))
            accumulate(f->candidate, f->previous_bin);
        if (!isolated) memcpy(f->reference, f->candidate, sizeof(f->reference));
        f->jump = 0;
        f->previous_bin = false;
    }

    // Use both the overall jump and its extent across the selected tones.
    unsigned floor = AMP_SCALE * 60 / 1000;
    uint64_t jump = f->have_reference ? distance_squared(f->reference, values) : 0;
    unsigned changed = 0;
    if (jump >= floor * floor * TONES) {
        for (unsigned i = 0; i < TONES; ++i) {
            int delta = (int)values[i] - f->reference[i];
            changed += delta >= (int)floor || delta <= -(int)floor;
        }
    }
    if (changed >= 2 || jump >= 4 * floor * floor * TONES) {
        memcpy(f->candidate, values, sizeof(f->candidate));
        f->jump = jump;
    } else {
        memcpy(f->reference, values, sizeof(f->reference));
        f->have_reference = true;
    }
    if (!f->jump || spike_filter == SPIKE_OBSERVE) accumulate(values, false);
}

bool detector_add_frame(const int8_t lltf[CSI_BYTES])
{
    unsigned energy = 0;
    // Leave out the first two tones, DC and guards, as in the S3 analysis.
    for (unsigned i = 2; i < 27; ++i) {
        energy += amplitude_squared(lltf, i);
    }
    for (unsigned i = 38; i < 64; ++i) {
        energy += amplitude_squared(lltf, i);
    }
    if (!energy) {
        return false;
    }
    float scale = AMP_SCALE / sqrtf(energy / 51.0f);
    uint16_t values[TONES];
    for (unsigned i = 0; i < TONES; ++i) {
        values[i] = (uint16_t)(scale * sqrtf(amplitude_squared(lltf, tones[i])) + 0.5f);
    }
    filter_frame(values);
    return true;
}

void detector_finish_bin(void)
{
    frame_filter_t *f = &samples.filter;
    if (f->jump && !f->previous_bin) {
        memcpy(f->prior_sums, samples.sums, sizeof(f->prior_sums));
        f->prior_frames = samples.frames;
        f->previous_bin = true;
    } else if (!samples.frames) {
        // Do not validate a suspect frame with a neighbour across a gap.
        *f = (frame_filter_t){0};
    }
    samples.valid[samples.next] = samples.frames != 0;
    if (samples.frames) {
        for (unsigned i = 0; i < TONES; ++i) {
            samples.amplitudes[samples.next][i] = samples.sums[i] / samples.frames;
        }
    }
    samples.next = (samples.next + 1) % BREATH_BINS;
    if (samples.length < BREATH_BINS) {
        ++samples.length;
    }
    samples.frames = 0;
    memset(samples.sums, 0, sizeof(samples.sums));
}

static int deviation(float centered, unsigned count)
{
    return (int)(sqrtf(fmaxf(centered, 0.0f) / (count * TONES)) * (1000.0f / AMP_SCALE) + 0.5f);
}

static int variation(unsigned bins, int *support)
{
    if (support) *support = SCORE_UNKNOWN;
    if (samples.length < bins) {
        return SCORE_UNKNOWN;
    }
    unsigned start = (samples.next + BREATH_BINS - bins) % BREATH_BINS;
    unsigned count = 0;
    float sums[TONES] = {0};
    float squares = 0.0f;
    for (unsigned i = 0; i < bins; ++i) {
        unsigned slot = (start + i) % BREATH_BINS;
        if (samples.valid[slot]) {
            ++count;
            for (unsigned tone = 0; tone < TONES; ++tone) {
                float value = samples.amplitudes[slot][tone];
                sums[tone] += value;
                squares += value * value;
            }
        }
    }
    if (count < bins * 9 / 10) {
        return SCORE_UNKNOWN;
    }
    float centered = squares;
    for (unsigned tone = 0; tone < TONES; ++tone) {
        centered -= sums[tone] * sums[tone] / count;
    }
    if (support) {
        // A single bin creates both a rising and a falling edge. Measure
        // the variation left after removing the bin farthest from the mean.
        for (unsigned tone = 0; tone < TONES; ++tone) sums[tone] /= count;
        float worst = 0.0f;
        for (unsigned i = 0; i < bins; ++i) {
            unsigned slot = (start + i) % BREATH_BINS;
            if (!samples.valid[slot]) continue;
            float distance = 0.0f;
            for (unsigned tone = 0; tone < TONES; ++tone) {
                float delta = samples.amplitudes[slot][tone] - sums[tone];
                distance += delta * delta;
            }
            worst = fmaxf(worst, distance);
        }
        *support = deviation(centered - worst * count / (count - 1), count - 1);
    }
    return deviation(centered, count);
}

static int motion_score(void)
{
    if (samples.length < MOTION_BINS) return SCORE_UNKNOWN;
    unsigned start = (samples.next + BREATH_BINS - MOTION_BINS) % BREATH_BINS;
    unsigned pairs = 0;
    float squares = 0;
    for (unsigned i = 1; i < MOTION_BINS; ++i) {
        unsigned before = (start + i - 1) % BREATH_BINS;
        unsigned after = (start + i) % BREATH_BINS;
        if (!samples.valid[before] || !samples.valid[after]) continue;
        ++pairs;
        for (unsigned tone = 0; tone < TONES; ++tone) {
            float difference = (float)samples.amplitudes[after][tone] - samples.amplitudes[before][tone];
            squares += difference * difference;
        }
    }
    // Missing bins are not bridged: a gap cannot become movement or quiet time.
    if (pairs < (MOTION_BINS - 1) * 9 / 10) return SCORE_UNKNOWN;
    return (int)(sqrtf(squares / (pairs * TONES)) * (1000.0f / AMP_SCALE) + 0.5f);
}

static bool breath_quality(void)
{
    if (samples.length < BREATH_BINS) {
        return false;
    }
    unsigned missing = 0;
    unsigned gap = 0;
    for (unsigned i = 0; i < BREATH_BINS; ++i) {
        if (samples.valid[(samples.next + i) % BREATH_BINS]) {
            gap = 0;
        } else {
            ++missing;
            if (++gap > BINS_PER_SECOND) {
                return false;
            }
        }
    }
    return missing <= BREATH_BINS / 10;
}

static void prepare_tone(unsigned tone)
{
    const float half = (BREATH_BINS - 1) / 2.0f;
    const float time_energy = BREATH_BINS * (BREATH_BINS * BREATH_BINS - 1) / 12.0f;
    float sum = 0.0f;
    float trend = 0.0f;
    unsigned first = 0;
    while (!samples.valid[(samples.next + first) % BREATH_BINS]) {
        ++first;
    }
    float last = samples.amplitudes[(samples.next + first) % BREATH_BINS][tone];
    for (unsigned i = 0; i < BREATH_BINS; ++i) {
        unsigned slot = (samples.next + i) % BREATH_BINS;
        if (samples.valid[slot]) {
            last = samples.amplitudes[slot][tone];
        }
        residual[i] = last / AMP_SCALE;
        sum += residual[i];
        trend += residual[i] * (i - half);
    }
    for (unsigned i = 0; i < BREATH_BINS; ++i) {
        residual[i] = hann[i] * (residual[i] - sum / BREATH_BINS - (i - half) * trend / time_energy);
    }
}

static void measure_breath(detection_t *result)
{
    float powers[FREQUENCIES] = {0};
    for (unsigned tone = 0; tone < TONES; ++tone) {
        prepare_tone(tone);
        for (unsigned f = 0; f < FREQUENCIES; ++f) {
            float previous = 0.0f;
            float older = 0.0f;
            for (unsigned i = 0; i < BREATH_BINS; ++i) {
                float next = breath_step(residual[i], goertzel[f], previous, older);
                older = previous;
                previous = next;
            }
            powers[f] += previous * previous + older * older - goertzel[f] * previous * older;
        }
    }
    unsigned peak = 0;
    for (unsigned f = 1; f < FREQUENCIES; ++f) {
        if (powers[f] > powers[peak]) {
            peak = f;
        }
    }
    result->breath = (int)(fmaxf(powers[peak], 0.0f) * 4000000.0f / (TONES * hann_sum * hann_sum) + 0.5f);
    result->breaths_tenths = (int)(frequency(peak) * 600.0f + 0.5f);
    float band = 0.0f, near = 0.0f;
    for (unsigned f = 0; f < FREQUENCIES; ++f) {
        float power = fmaxf(0.0f, powers[f]);
        band += power;
        if (f + 2 >= peak && f <= peak + 2) near += power;
    }
    result->concentration = band > 0.0f ? (int)(100.0f * near / band) : 0;
}

void detector_finish_second(detection_t *out)
{
    int support;
    int walk = variation(walk_bins, out ? &support : NULL);
    samples.walk_history[samples.walk_next] = walk;
    samples.walk_next = (samples.walk_next + 1) % BREATH_SECONDS;
    unsigned isolated = samples.isolated;
    samples.isolated = 0;
    if (!out) return;
    *out = (detection_t){.walk = walk, .motion = motion_score(), .breath = SCORE_UNKNOWN,
                         .breaths_tenths = SCORE_UNKNOWN, .recent_walk = SCORE_UNKNOWN,
                         .isolated = isolated, .concentration = SCORE_UNKNOWN,
                         .walk_support = support, .motion_support = SCORE_UNKNOWN};
    if (out->motion >= 0) variation(MOTION_BINS, &out->motion_support);
    if (breath_quality()) {
        for (unsigned i = 0; i < BREATH_SECONDS; ++i) {
            if (samples.walk_history[i] > out->recent_walk) {
                out->recent_walk = samples.walk_history[i];
            }
        }
        measure_breath(out);
    }
}
