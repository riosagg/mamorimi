/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "dev_csi.h"
#include "measurement.h"
#include <assert.h>
#include <string.h>

static int64_t now;
int64_t esp_timer_get_time(void) { return now; }
static const csi_profile_t a = {.length = 125, .channel = 1, .mode = 1, .rate = 7};
static const csi_profile_t b = {.length = 82, .channel = 1, .mode = 1, .rate = 7};
static measurement_t meter;
static measurement_snapshot_t latest;
static measurement_link_t link = {.epoch = 1, .connected = true, .dns_active = true};

static void step(const measurement_frame_t *frame)
{
    if (frame) {
        dev_csi_count(DEV_CALLBACK);
        dev_csi_count(DEV_QUEUED);
    }
    measurement_snapshot_t sample;
    if (measurement_step(&meter, now, link, frame, &sample) != MEASUREMENT_WAIT) latest = sample;
}

static dev_csi_event_t take(unsigned reason, uint64_t seq)
{
    dev_csi_event_t event;
    uint64_t actual;
    assert(dev_csi_next_event(&event, &actual));
    assert(actual == seq && event.reason == reason && event.time_us <= now);
    return event;
}

static void test_profile_change(void)
{
    // Keep all 16 frames/s. Change which profile spans all five bins for
    // exactly one second. Both changes invalidate the just-finished second.
    measurement_init(&meter);
    step(NULL);
    measurement_frame_t frame = {.epoch = link.epoch};
    memset(frame.lltf, 4, sizeof(frame.lltf));
    dev_csi_snapshot_t snap;
    for (unsigned second = 0; second < 48; ++second) {
        for (unsigned bin = 0; bin < 5; ++bin) {
            frame.bin = second * 5 + bin;
            now = frame.bin * MEASUREMENT_BIN_US;
            step(NULL);
            unsigned count_a = second == 40 ? (bin < 2 ? 4 : bin == 2 ? 2 : 0) : 2;
            unsigned count_b = second == 40 ? (bin == 0 ? 2 : 1) : (bin < 3 ? 2 : 0);
            for (unsigned i = 0; i < count_a + count_b; ++i) {
                now += 10000;
                frame.profile = i < count_a ? a : b;
                step(&frame);
            }
            now = (frame.bin + 1) * MEASUREMENT_BIN_US - 1;
            step(NULL);
        }
        dev_csi_snapshot(&snap);
        assert(snap.totals.csi[DEV_RECEIVED] == (second + 1) * 16);
        assert(snap.totals.csi[DEV_RECEIVED] == snap.totals.csi[DEV_ACCEPTED] +
                                               snap.totals.csi[DEV_PROFILE_DROP]);
        if (second == 40) assert(latest.valid && latest.ready && latest.counts.received == 16);
        if (second == 41 || second == 42)
            assert(!latest.valid && !latest.counts.received && !latest.counts.accepted);
        if (second == 43) assert(latest.counts.received == 16 && latest.counts.accepted == 10);
    }
    assert(snap.event_seq == 3 && !snap.lost);
    dev_csi_event_t initial = take(DEV_INITIAL, 1);
    assert(!initial.before.length && initial.after.length == 125 && initial.new_bins == 5);
    dev_csi_event_t ab = take(DEV_SPARSE, 2);
    assert(ab.before.length == 125 && ab.after.length == 82 && ab.old_bins == 3 && ab.new_bins == 5);
    dev_csi_event_t ba = take(DEV_SPARSE, 3);
    assert(ba.before.length == 82 && ba.after.length == 125 && ba.time_us - ab.time_us == 1000000);

    // Out-of-bin, invalid energy and reset-discarded frames stay distinct.
    uint64_t accepted = snap.totals.csi[DEV_ACCEPTED];
    --frame.bin;
    step(&frame);
    ++frame.bin;
    memset(frame.lltf, 0, sizeof(frame.lltf));
    frame.profile = a;
    step(&frame);
    ++link.epoch;
    link.dns_active = false;
    now += 40000000;
    step(&frame);
    step(&frame);
    dev_csi_event_t reset = take(DEV_WIFI_CHANGE | DEV_MODE_CHANGE | DEV_STALE_HISTORY, 4);
    assert(reset.old_mode == CSI_HOME_DNS && reset.new_mode == CSI_HOME_PING && !reset.after.length);
    dev_csi_count(DEV_CALLBACK);
    dev_csi_count(DEV_REJECTED);
    dev_csi_count(DEV_CALLBACK);
    dev_csi_count(DEV_QUEUE_DROP);
    dev_csi_snapshot(&snap);
    const uint64_t *c = snap.totals.csi;
    assert(c[DEV_STALE] == 3 && c[DEV_INVALID] == 1 && c[DEV_ACCEPTED] == accepted);
    assert(c[DEV_CALLBACK] == c[DEV_QUEUED] + c[DEV_QUEUE_DROP] + c[DEV_REJECTED]);
    assert(c[DEV_QUEUED] == c[DEV_RECEIVED] + c[DEV_STALE]);
}

static void test_events(void)
{
    csi_selector_t s;
    csi_selector_reset(&s, 0, CSI_HOME_DNS);
    for (unsigned i = 0; i < 5; ++i) csi_selector_accept(&s, i, a);
    assert(!csi_selector_advance(&s, 5));
    take(DEV_REACQUIRED, 5);
    for (unsigned bin = 5; bin < 15; ++bin) {
        if (bin % 5 != 4) assert(csi_selector_accept(&s, bin, a));
        assert(!csi_selector_accept(&s, bin, b));
        assert(csi_selector_advance(&s, bin + 1) == (bin == 14));
    }
    dev_csi_event_t better = take(DEV_BETTER_COVERAGE, 6);
    assert(better.old_bins == 4 && better.new_bins == 5);
    assert(csi_selector_advance(&s, 25));
    take(DEV_TIMEOUT, 7);
    for (unsigned i = 0; i < DEV_EVENT_CAPACITY + 3; ++i) {
        ++now;
        dev_csi_event(DEV_WIFI_CHANGE, &s, s.mode, (csi_profile_t){0}, 0, 0);
    }
    dev_csi_snapshot_t snap;
    dev_csi_snapshot(&snap);
    assert(snap.lost == 3 && snap.event_seq == 26);
    for (unsigned i = 0; i < DEV_EVENT_CAPACITY; ++i) take(DEV_WIFI_CHANGE, 11 + i);
    dev_csi_event_t e;
    uint64_t seq;
    assert(!dev_csi_next_event(&e, &seq));
}

// Actual USB output feeds the PC reader test. Include a stale publication,
// an empty latency interval, multiple events, and a pending reply.
static void print_fixture(void)
{
    csi_selector_t selector = {.mode = CSI_HOME_DNS, .selected = a};
    dev_csi_event(DEV_SPARSE, &selector, CSI_HOME_DNS, b, 2, 5);
    dev_csi_event(DEV_WIFI_CHANGE | DEV_MODE_CHANGE, &selector, CSI_HOME_PING, (csi_profile_t){0}, 0, 0);
    dev_csi_event(DEV_TIMEOUT, &selector, CSI_HOME_DNS, (csi_profile_t){0}, 0, 0);
    dev_dns_sent(0, now);
    dev_csi_print(0);
    now += 1300000;
    dev_dns_reply(0);
    dev_csi_count(DEV_CALLBACK);
    dev_csi_print(now - 3000000);
    now += 1000000;
    dev_csi_print(now);
}

int main(void)
{
    test_profile_change();
    test_events();
    print_fixture();
}
