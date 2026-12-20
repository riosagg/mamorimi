/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

// The C3 uses software floating point. Specialize only the inner Goertzel
// recurrence, preserving the three binary32 roundings of the native expression.
#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3 && !defined(__FAST_MATH__)
#include <float.h>
#include <stdint.h>
#include <string.h>

_Static_assert(sizeof(float) == 4 && sizeof(unsigned) == 4 && FLT_RADIX == 2 &&
               FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128, "C3 requires binary32 and 32-bit clz");

static inline uint32_t breath_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static inline float breath_float(uint32_t bits)
{
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static inline __attribute__((always_inline)) float breath_multiply(float coefficient, float value)
{
    uint32_t a = breath_bits(value), b = breath_bits(coefficient);
    unsigned exponent = (a << 1) >> 24;
    // All current coefficients are in [1, 2). Use native arithmetic for a
    // different frequency range, zeros, subnormals and possible overflow.
    if (exponent == 0 || exponent >= 254 || b < 0x3f800000u || b >= 0x40000000u)
        return coefficient * value;

    // Align each 24-bit significand to bit 31. The product starts at bit
    // 62 or 63. The low word supplies the sticky bit for ties-to-even.
    uint64_t product = (uint64_t)((a << 8) | 0x80000000u) * ((b << 8) | 0x80000000u);
    uint32_t high = product >> 32, carry = high >> 31;
    unsigned shift = 7 + carry;
    uint32_t round_up = ((high >> shift) & 1u) | ((uint32_t)product != 0);
    uint32_t significand = (high + ((1u << (shift - 1)) - 1u) + round_up) >> shift;
    // Adding the implicit leading bit restores one exponent unit.
    return breath_float((a & 0xff800000u) - ((1u - carry) << 23) + significand);
}

static inline __attribute__((always_inline)) float breath_add(float x, float y)
{
    uint32_t a = breath_bits(x), b = breath_bits(y);
    // Keep the larger magnitude first so subtraction cannot go negative.
    if ((a << 1) < (b << 1)) {
        uint32_t tmp = a;
        a = b;
        b = tmp;
    }
    unsigned ea = (a << 1) >> 24, eb = (b << 1) >> 24;
    if (eb == 0 || ea >= 254) return x + y;
    unsigned gap = ea - eb;
    if (gap > 25) return breath_float(a);

    // Three low bits hold guard, round and sticky during alignment.
    uint32_t p = ((a & 0x7fffffu) | 0x800000u) << 3;
    uint32_t q = ((b & 0x7fffffu) | 0x800000u) << 3;
    q = (q >> gap) | ((q & ((1u << gap) - 1u)) != 0);
    uint32_t sign_exponent = (a & 0xff800000u) - 0x800000u;
    uint32_t result;
    if ((a ^ b) >> 31) {
        result = p - q;
        if (!result) return 0.0f;
        if (result < 0x4000000u) {
            // Cancellation can remove several leading bits. Let the normal
            // floating-point implementation handle a subnormal result.
            unsigned shift = result >= 0x2000000u ? 1u : (unsigned)__builtin_clz(result) - 5u;
            if (shift >= ea) return x + y;
            result <<= shift;
            sign_exponent -= shift << 23;
        }
    } else {
        result = p + q;
        if (result >= 0x8000000u) {
            result = (result >> 1) | (result & 1u);
            sign_exponent += 0x800000u;
        }
    }
    return breath_float(sign_exponent + ((result + 3u + ((result >> 3) & 1u)) >> 3));
}

static inline __attribute__((always_inline)) float breath_step(float sample, float coefficient,
                                                               float previous, float older)
{
    return breath_add(breath_add(sample, breath_multiply(coefficient, previous)), -older);
}
#else
// The S3 already has hardware floating-point instructions.
static inline float breath_step(float sample, float coefficient, float previous, float older)
{
    return sample + coefficient * previous - older;
}
#endif
