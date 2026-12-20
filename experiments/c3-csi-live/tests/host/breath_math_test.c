/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "breath_math.h"
#include "detector.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

#ifdef CONFIG_IDF_TARGET_ESP32C3
static void same_float(float actual, float expected)
{
    assert(breath_bits(actual) == breath_bits(expected) || (isnan(actual) && isnan(expected)));
}

static uint32_t random_word(void)
{
    static uint32_t state = 0x66774731u;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static void check_rounding(void)
{
    // Include ties at even and odd significands, adjacent powers of two,
    // cancellation, signed zeros, subnormals and both coefficient boundaries.
    const float edge[] = {
        0.0f, -0.0f, 0x1p-149f, 0x1.fffffcp-127f, 0x1p-126f, 0x1.000002p-126f,
        0x1p-25f, 0x1p-24f, 0x1.fffffep-1f, 1.0f, 0x1.000002p0f, 0x1.fffffep0f,
        2.0f, FLT_MAX, INFINITY, NAN,
    };
    for (unsigned i = 0; i < sizeof(edge) / sizeof(edge[0]); ++i) {
        for (unsigned j = 0; j < sizeof(edge) / sizeof(edge[0]); ++j) {
            float x = edge[i], y = edge[j];
            same_float(breath_add(x, y), x + y);
            same_float(breath_add(-x, y), -x + y);
            same_float(breath_add(-x, -y), -x - y);
            same_float(breath_multiply(x, y), x * y);
            same_float(breath_multiply(x, -y), x * -y);
        }
    }
    for (unsigned i = 0; i < 250000; ++i) {
        uint32_t a = random_word(), b = random_word();
        // Bias towards nearly equal magnitudes and alignment gaps of 0..25.
        if (i % 3) {
            unsigned gap = i % 3 == 1 ? 0 : random_word() % 26;
            b = (b & 0x807fffffu) | ((a - (gap << 23)) & 0x7f800000u);
        }
        float x = breath_float(a), y = breath_float(b);
        float k = breath_float(0x3f800000u | (random_word() & 0x7fffffu));
        same_float(breath_add(x, y), x + y);
        same_float(breath_multiply(k, x), k * x);
        same_float(breath_step(x, k, y, x), x + k * y - x);
    }
}
#endif

// Run this replay twice and compare every reported score and peak frequency.
// Both builds call the production detector, with no test hooks in firmware.
int main(void)
{
#ifdef CONFIG_IDF_TARGET_ESP32C3
    check_rounding();
#endif
    detector_init();
    unsigned low = 0, high = 0, missing = 0;
    for (unsigned second = 0; second < 240; ++second) {
        for (unsigned bin = 0; bin < BINS_PER_SECOND; ++bin) {
            if (second != 170 && second != 171 && !(second == 90 && bin == 2)) {
                unsigned n = second * BINS_PER_SECOND + bin;
                float hz = second < 110 ? 0.14f : second < 160 ? 0.275f : 0.42f;
                float amplitude = second < 50 ? 0.0f : second < 100 ? 1.0f : 4.0f;
                int8_t frame[CSI_BYTES] = {0};
                for (unsigned i = 0; i < CSI_BYTES; i += 2) {
                    float phase = 6.28318530718f * hz * n / BINS_PER_SECOND + i * 0.13f;
                    frame[i] = (int8_t)(56 + lroundf(amplitude * sinf(phase)));
                }
                assert(detector_add_frame(frame));
            }
            detector_finish_bin();
        }
        detection_t result;
        detector_finish_second(&result);
        if (result.breath == SCORE_UNKNOWN) missing += second >= BREATH_SECONDS;
        else if (result.breath < 50) ++low;
        else ++high;
        printf("%u %d %d %d %d %d %d\n", second, result.walk, result.motion, result.recent_walk,
               result.breath, result.breaths_tenths, result.concentration);
    }
    assert(low && high && missing);
    return 0;
}
