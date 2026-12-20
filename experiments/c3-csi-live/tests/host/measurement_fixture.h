/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <assert.h>
#include <string.h>

#include "measurement.h"

static inline void start_measurement(measurement_t *meter, measurement_link_t link)
{
    measurement_init(meter);
    measurement_snapshot_t sample;
    assert(measurement_step(meter, 0, (measurement_link_t){0}, NULL, &sample) == MEASUREMENT_SECOND);
    assert(!sample.ready && !sample.valid);
    assert(measurement_step(meter, 1, link, NULL, &sample) == MEASUREMENT_INVALIDATED);
}

// Feed one complete second of synthetic, stationary CSI at 10 frames/s.
// Call with consecutive end times after starting the link at a second boundary.
static inline measurement_snapshot_t profile_second(measurement_t *meter, measurement_link_t link,
                                                     int64_t second, uint8_t channel)
{
    measurement_frame_t frame = {.epoch = link.epoch,
        .profile = {.length = 125, .channel = channel, .mode = 1, .rate = 7}};
    memset(frame.lltf, 4, sizeof(frame.lltf));
    measurement_snapshot_t sample;
    int64_t end = second * INT64_C(1000000);
    for (int64_t t = end - 990000; t < end; t += 100000) {
        frame.bin = t / MEASUREMENT_BIN_US;
        assert(measurement_step(meter, t, link, &frame, &sample) == MEASUREMENT_WAIT);
    }
    assert(measurement_step(meter, end, link, NULL, &sample) == MEASUREMENT_SECOND);
    assert(sample.second == second);
    return sample;
}

static inline measurement_snapshot_t steady_second(measurement_t *meter, measurement_link_t link,
                                                    int64_t second)
{
    return profile_second(meter, link, second, 1);
}
