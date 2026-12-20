/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "measurement_fixture.h"

#include <stdio.h>

static void csi_selection_tests(void)
{
    const csi_profile_t regular = {.length=125,.channel=1,.mode=1,.rate=7};
    const csi_profile_t burst = {.length=82,.channel=1,.mode=0,.rate=11};
    csi_selector_t selector;
    csi_selector_reset(&selector, 3, CSI_HOME_DNS);
    // More packets, but all in one bin. A dashboard burst alone cannot
    // lock the detector, even if the sampling window straddles a second.
    for (int i=0; i<12; ++i) assert(!csi_selector_accept(&selector, 3, burst));
    assert(!csi_selector_advance(&selector, 8) && !selector.selected.length);
    for (int i=0; i<12; ++i) assert(!csi_selector_accept(&selector, 8, burst));
    for (unsigned b=8; b<13; ++b) assert(!csi_selector_accept(&selector, b, regular));
    assert(!csi_selector_advance(&selector, 13) && selector.selected.length==regular.length);

    // Keep the current profile on a tie and on one isolated missed bin.
    for (unsigned b=13; b<23; ++b) {
        if (b!=20) assert(csi_selector_accept(&selector, b, regular));
        for (int i=0; i<3; ++i) assert(!csi_selector_accept(&selector, b, burst));
        assert(!csi_selector_advance(&selector, b+1));
    }
    assert(selector.selected.length==regular.length);
    assert(!csi_selector_advance(&selector, 28));
    assert(csi_selector_advance(&selector, 33) && !selector.selected.length);

    // After a pause another profile can lock first. Even if it continues
    // at 3 frames/s, a newly regular stream must displace it in one window.
    for (unsigned b=33; b<38; ++b) assert(!csi_selector_accept(&selector, b, burst));
    assert(!csi_selector_advance(&selector, 38) && selector.selected.length==burst.length);
    for (unsigned b=38; b<43; ++b) {
        if (b<41) assert(csi_selector_accept(&selector, b, burst));
        for (int i=0; i<2; ++i) assert(!csi_selector_accept(&selector, b, regular));
        assert(csi_selector_advance(&selector, b+1)==(b==42));
    }
    assert(selector.selected.length==regular.length);
    assert(csi_selector_accept(&selector, 43, regular));
    assert(!csi_selector_accept(&selector, 43, burst));

    // Home ping retains the original count-based choice and strict matching.
    csi_selector_reset(&selector, 50, CSI_HOME_PING);
    for (int i=0; i<6; ++i) assert(!csi_selector_accept(&selector, 50, burst));
    for (unsigned b=50; b<55; ++b) assert(!csi_selector_accept(&selector, b, regular));
    assert(!csi_selector_advance(&selector, 55) && selector.selected.length==burst.length);
    for (unsigned b=55; b<65; ++b) {
        if (b%5==0) assert(csi_selector_accept(&selector, b, burst));
        assert(!csi_selector_accept(&selector, b, regular));
        assert(!csi_selector_advance(&selector, b+1));
    }
    // Direct mode must also recover if the initially regular stream turns sparse.
    csi_selector_reset(&selector, 65, CSI_DIRECT_PING);
    for (unsigned b=65; b<70; ++b) csi_selector_accept(&selector, b, burst);
    assert(!csi_selector_advance(&selector, 70) && selector.selected.length==burst.length);
    for (unsigned b=70; b<75; ++b) {
        if (b==70) assert(csi_selector_accept(&selector, b, burst));
        assert(!csi_selector_accept(&selector, b, regular));
    }
    assert(csi_selector_advance(&selector, 75) && selector.selected.length==regular.length);
    csi_profile_t other_rate = regular;
    other_rate.rate = 6;
    assert(csi_selector_accept(&selector, 75, other_rate));
    puts("CSI selection verified: sparse bursts, coverage, hysteresis, timeout, reacquisition and ping.");
}

static void csi_profile_tests(csi_mode_t mode)
{
    bool adaptive = mode == CSI_HOME_DNS || mode == CSI_DIRECT_PING;
    const csi_profile_t base = {.length=125,.channel=1,.mode=1,.rate=7};
    csi_profile_t switched = base;
    for (unsigned rate=0; rate<=7; ++rate) {
        switched.rate = rate;
        assert(csi_same_group(base, switched, mode) == (adaptive || rate == 7));
        assert(csi_same_group(switched, base, mode) == (adaptive || rate == 7));
    }
    csi_profile_t incompatible[] = {
        {.length=124,.channel=1,.mode=1,.rate=6},
        {.length=125,.channel=2,.mode=1,.rate=6},
        {.length=125,.channel=1,.mode=0,.rate=6},
        {.length=125,.channel=1,.mode=1,.rate=8},
        {.length=125,.channel=1,.mode=1,.rate=6,.stbc=1},
        {.length=125,.channel=1,.mode=1,.rate=6,.antenna=1},
    };
    for (unsigned i=0; i<sizeof(incompatible)/sizeof(*incompatible); ++i) {
        assert(!csi_same_group(base, incompatible[i], mode));
        assert(csi_same_group(incompatible[i], incompatible[i], mode));
    }
    csi_profile_t legacy = incompatible[2], coded = incompatible[4];
    legacy.rate = coded.rate = 7;
    assert(!csi_same_group(legacy, incompatible[2], mode));
    assert(!csi_same_group(coded, incompatible[4], mode));
}

static void home_rate_recovery_test(void)
{
    // Reproduce the C3's 10/9/10/10 frames on another rate, then six
    // more in the next second. Use a constant dummy LLTF throughout.
    const csi_profile_t base = {.length=125,.channel=1,.mode=1,.rate=7};
    csi_profile_t switched = base;
    switched.rate = 6;
    int8_t steady[CSI_BYTES];
    memset(steady, 4, sizeof(steady));
    for (int dns=0; dns<=1; ++dns) {
        csi_mode_t mode = dns ? CSI_HOME_DNS : CSI_HOME_PING;
        recovery_state_t state;
        recovery_state_init(&state);
        detector_init();
        for (unsigned second=1; second<=75; ++second) {
            for (unsigned bin=0; bin<BINS_PER_SECOND; ++bin) {
                bool changed = (second>=36 && second<40) || (second==40 && bin<3);
                csi_profile_t profile = changed ? switched : base;
                if (second<75 && csi_same_group(base, profile, mode)) {
                    detector_add_frame(steady);
                    if (second!=37 || bin!=0) detector_add_frame(steady);
                }
                detector_finish_bin();
            }
            detection_t result;
            detector_finish_second(&result);
            bool ready = recovery_state_step(&state, second, true, true, result.walk>=0);
            if (second==35 || second==73 || second==74) assert(ready);
            if (second>=36 && second<73) assert(ready == (bool)dns);
            if (dns && second>=36 && second<75) assert(result.walk==0 && result.motion==0);
            // A genuine gap must still suspend monitoring, even in DNS mode.
            if (second==75) assert(!ready && result.walk==SCORE_UNKNOWN && result.motion==SCORE_UNKNOWN);
        }
    }
    puts("CSI profiles verified: DNS and direct HT20 rate changes, strict home ping, real gaps and readiness.");
}

static void motion_detector_tests(void)
{
    int8_t steady[CSI_BYTES]={0},changed[CSI_BYTES];
    for(unsigned i=0;i<CSI_BYTES;i+=2)steady[i]=20;
    memcpy(changed,steady,sizeof(changed));changed[4]=70;changed[10]=70;changed[16]=70;
    detector_init();
    detection_t result;
    detector_finish_second(&result);
    assert(result.motion==SCORE_UNKNOWN);
    for(unsigned i=0;i<WALK_SECONDS*BINS_PER_SECOND;++i){detector_add_frame(steady);detector_finish_bin();}
    detector_finish_second(&result);
    assert(result.motion==0 && result.walk==0);
    // Corroborate the step even when look-ahead filtering is enabled.
    detector_add_frame(changed);detector_add_frame(changed);detector_finish_bin();
    detector_finish_second(&result);
    assert(result.motion>0);
    for(unsigned i=0;i<MOTION_SECONDS*BINS_PER_SECOND;++i){detector_add_frame(steady);detector_finish_bin();}
    detector_finish_second(&result);
    assert(result.motion==0 && result.walk>0);
    for(unsigned i=0;i<3;++i)detector_finish_bin();
    detector_finish_second(&result);
    assert(result.motion==SCORE_UNKNOWN);
    puts("Motion detector verified: steady baseline, transient response, distinct 2s/4s windows and missing-data rejection.");
}

static const measurement_link_t home = {
    .epoch = 1, .has_ip = true, .connected = true, .dns_eligible = true, .dns_active = true,
};

static void assert_unavailable(measurement_snapshot_t s)
{
    assert(!s.ready && !s.valid && !s.stable_seconds && !s.counts.accepted);
    assert(s.detection.walk == SCORE_UNKNOWN && s.detection.motion == SCORE_UNKNOWN);
    assert(s.detection.breath == SCORE_UNKNOWN && s.detection.recent_walk == SCORE_UNKNOWN);
    assert(s.detection.breaths_tenths == SCORE_UNKNOWN);
}

static void headless_and_reader_tests(void)
{
    measurement_t meter;
    start_measurement(&meter, home);
    measurement_snapshot_t published;
    // No viewer, wall clock or network callback drives the half-hour replay.
    for (int i = 1; i <= 1800; ++i) {
        published = steady_second(&meter, home, i);
        assert(published.counts.received == 10 && published.counts.accepted == (i == 1 ? 0 : 10));
        assert(published.valid == (i > WALK_SECONDS));
        assert(published.ready == (i >= WALK_SECONDS + RECOVERY_STABLE_SECONDS));
    }
    assert(published.stable_seconds == RECOVERY_STABLE_SECONDS && published.detection.walk == 0);
    // Each reader invalidates only its own copy, even on a same-lease mode change.
    for (int i = 0; i < 4; ++i) {
        measurement_snapshot_t copy = published;
        assert(measurement_validate(&copy, home, published.published_us + 1999999));
        assert(copy.ready && copy.counts.accepted == 10);
        measurement_link_t current = home;
        if (i == 0) ++current.epoch;
        if (i == 1) current.connected = false;
        if (i == 2) current.dns_active = false;
        assert(!measurement_validate(&copy, current, published.published_us + (i == 3 ? 2000000 : 0)));
        assert(copy.link.epoch == current.epoch && copy.link.connected == current.connected);
        assert_unavailable(copy);
    }
    assert(published.ready && published.counts.accepted == 10);
    puts("Measurement snapshots passed: 30 minutes headless, independent readers, expiry and stale links.");
}

static void dashboard_traffic_test(measurement_link_t link)
{
    measurement_t meter;
    start_measurement(&meter, link);
    measurement_frame_t probe = {.epoch = link.epoch,
        .profile = {.length = 125, .channel = 1, .mode = 1, .rate = 7}};
    measurement_frame_t burst = {.epoch = link.epoch,
        .profile = {.length = 82, .channel = 1, .mode = 0, .rate = 11}};
    memset(probe.lltf, 4, sizeof(probe.lltf));
    memset(burst.lltf, 4, sizeof(burst.lltf));
    measurement_snapshot_t sample;
    for (int i = 0; i < 70; ++i) {
        int64_t start = i * INT64_C(1000000);
        // Replay alternating large and small bursts alongside regular direct ping.
        int packets = link.direct ? (i % 2 ? 3 : 20) : 12;
        burst.bin = start / MEASUREMENT_BIN_US;
        for (int j = 0; j < packets; ++j)
            assert(measurement_step(&meter, start + 1000 + j, link, &burst, &sample) == MEASUREMENT_WAIT);
        // At startup neither rate alone covers four bins. Later, switch
        // for ten seconds and briefly again within a single second.
        for (int j = 0; j < 10; ++j) {
            bool changed = (!i && j >= 6) || (i >= 35 && i < 45) || (i == 55 && j < 6);
            probe.profile.rate = changed ? 4 : 7;
            int64_t arrival = start + 10000 + j * 100000;
            probe.bin = arrival / MEASUREMENT_BIN_US;
            // A busy login delays the consumer. Keep the queued frames' actual bins.
            int64_t wake = i == 36 && j < 5 ? start + 450000 : arrival;
            assert(measurement_step(&meter, wake, link, &probe, &sample) == MEASUREMENT_WAIT);
        }
        assert(measurement_step(&meter, start + 1000000, link, NULL, &sample) == MEASUREMENT_SECOND);
        assert(sample.counts.received == (unsigned)packets + 10);
        if (i) {
            assert(sample.counts.accepted == 10 && sample.counts.bins == 0x1f);
            unsigned expected = (i >= 35 && i < 45) ? 10 : (i == 55 ? 6 : 0);
            assert(sample.counts.other_rate == expected);
        }
        if (i >= 10) assert(sample.valid && !sample.detection.walk && !sample.detection.motion);
        if (i >= 34) assert(sample.ready);
    }
    // Even ten compatible frames in a single bin cannot fill the missing time.
    for (int j = 0; j < 10; ++j) {
        int64_t arrival = 70010000 + j * 10000;
        probe.bin = arrival / MEASUREMENT_BIN_US;
        probe.profile.rate = j % 8;
        assert(measurement_step(&meter, arrival, link, &probe, &sample) == MEASUREMENT_WAIT);
    }
    assert(measurement_step(&meter, 71000000, link, NULL, &sample) == MEASUREMENT_SECOND);
    assert(sample.counts.accepted == 10 && sample.counts.bins == 1);
    assert(sample.detection.walk == SCORE_UNKNOWN && sample.detection.motion == SCORE_UNKNOWN);
    puts(link.direct ? "Direct ping passed: 60 seconds of scores despite 3/20-frame bursts and HT20 rate changes."
                     : "Dashboard traffic passed: sparse bursts, queued frames, HT20 rate changes and uninterrupted scores.");
}

static void recovery_window_tests(void)
{
    // A missing score is never a quiet second. Only the local gate may
    // resume sooner after a fully qualified, uninterrupted connection.
    for (int loss = 1; loss <= 11; ++loss) {
        recovery_state_t local, notify;
        recovery_state_init(&local);
        recovery_state_init(&notify);
        for (int t = 1; t <= 30; ++t) {
            assert(recovery_measurement_step(&local, t, true, true) == (t == 30));
            assert(recovery_state_step(&notify, t, true, true, true) == (t == 30));
        }
        for (int t = 31; t <= 30 + loss; ++t) {
            assert(!recovery_measurement_step(&local, t, true, false));
            assert(!recovery_state_step(&notify, t, true, true, false));
        }
        int resume = loss < 5 ? 1 : loss < 10 ? 10 : 30;
        for (int i = 1; i <= 30; ++i) {
            int t = 30 + loss + i;
            assert(recovery_measurement_step(&local, t, true, true) == (i >= resume));
            assert(recovery_measurement_step(&local, t, true, true) == (i >= resume));
            assert(local.stable_seconds == (unsigned)i);
            if (i < resume) assert(recovery_required_seconds(&local) == (unsigned)resume);
            assert(recovery_state_step(&notify, t, true, true, true) == (loss < 5 || i == 30));
            assert(recovery_required_seconds(&notify) == 30);
        }
    }

    for (int mode = 0; mode < 6; ++mode) {
        recovery_state_t s;
        recovery_state_init(&s);
        int t = 0;
        for (int i = 0; i < (mode == 0 ? 29 : 30); ++i)
            recovery_measurement_step(&s, ++t, true, true);
        for (int i = 0; i < 7; ++i)
            assert(!recovery_measurement_step(&s, ++t, mode != 1 || i != 4, false));
        if (mode == 2) ++t; // No sample from the scheduler.
        if (mode == 3) recovery_state_restart(&s); // New link before a valid score.
        if (mode >= 4) {
            for (int i = 1; i <= (mode == 4 ? 9 : 12); ++i)
                assert(recovery_measurement_step(&s, ++t, true, true) == (i >= 10));
            // Further losses before a full 30-second run cannot renew the shortcut.
            for (int i = 0; i < 5; ++i) assert(!recovery_measurement_step(&s, ++t, true, false));
        }
        for (int i = 1; i <= 30; ++i)
            assert(recovery_measurement_step(&s, ++t, true, true) == (i == 30));
    }
    puts("Recovery windows passed: 1-4, 5-9, 10+ missing scores, repeated losses and independent notification gate.");
}

static void brief_stream_loss_tests(void)
{
    for (int change = 0; change < 4; ++change) {
        measurement_link_t link = home;
        measurement_t meter;
        start_measurement(&meter, link);
        measurement_snapshot_t sample;
        for (int i = 1; i <= 40; ++i) sample = steady_second(&meter, link, i);
        assert(sample.ready);
        // Three seconds without frames, then enough fresh bins for the walk
        // score. The selector expires and must reacquire the stream.
        for (int i = 41; i <= 43; ++i) {
            int64_t t = i * INT64_C(1000000);
            measurement_event_t event = measurement_step(&meter, t, link, NULL, &sample);
            if (event == MEASUREMENT_INVALIDATED)
                event = measurement_step(&meter, t + 850000, link, NULL, &sample);
            assert(event == MEASUREMENT_SECOND && !sample.ready && !sample.valid);
        }
        if (change == 1) ++link.epoch;
        if (change == 2) link.dns_active = false;
        if (change == 1 || change == 2)
            assert(measurement_step(&meter, 43950000, link, NULL, &sample) == MEASUREMENT_INVALIDATED);
        int valid = 0;
        for (int i = 44; i <= 80; ++i) {
            sample = profile_second(&meter, link, i, change == 3 ? 6 : 1);
            if (sample.valid) ++valid;
            else assert(!valid);
            if (!change) assert(sample.valid == (i >= 48));
            assert(sample.ready == (valid >= (change ? 30 : 10)));
            if (valid && !sample.ready) assert(sample.required_seconds == (change ? 30u : 10u));
        }
        assert(sample.ready);
    }
    puts("Stream replay passed: 3s of packet loss, 7 missing scores, 16s wait; new Wi-Fi, mode or profile require 30s.");
}

static void outage_tests(void)
{
    measurement_t meter;
    measurement_link_t link = home;
    start_measurement(&meter, link);
    measurement_snapshot_t sample;
    for (int i = 1; i <= 40; ++i) sample = steady_second(&meter, link, i);
    assert(sample.ready);
    // A DNS reply and an empty CSI frame must not become an observation.
    link.dns_sent = link.dns_replies = 410;
    measurement_frame_t empty = {.epoch = link.epoch, .bin = 200,
        .profile = {.length = 125, .channel = 1, .mode = 1, .rate = 7}};
    assert(measurement_step(&meter, 40010000, link, &empty, &sample) == MEASUREMENT_WAIT);
    assert(measurement_step(&meter, 41000000, link, NULL, &sample) == MEASUREMENT_SECOND);
    assert_unavailable(sample);
    assert(sample.link.dns_replies == 410 && sample.counts.received == 1);
    for (int i = 42; i <= 45; ++i) sample = steady_second(&meter, link, i);
    assert(sample.ready && sample.stable_seconds == 1); // Brief gap retained qualification.

    // Loss of the selected stream invalidates it, even while Wi-Fi remains up.
    for (int i = 46; i <= 53; ++i) {
        int64_t t = i * INT64_C(1000000);
        measurement_event_t event = measurement_step(&meter, t, link, NULL, &sample);
        if (event == MEASUREMENT_INVALIDATED) {
            assert_unavailable(sample);
            event = measurement_step(&meter, t + 850000, link, NULL, &sample);
        }
        assert(event == MEASUREMENT_SECOND);
        assert_unavailable(sample);
        // The last matched bin expires just before second 47. Its invalidation
        // clears the snapshot but must not trigger a second notification tick.
        event = measurement_step(&meter, t + 950000, link, NULL, &sample);
        assert(event == (i == 46 ? MEASUREMENT_INVALIDATED : MEASUREMENT_WAIT));
    }
    // A mode change starts a new selection window without counting the second twice.
    link.dns_active = false;
    assert(measurement_step(&meter, 53960000, link, NULL, &sample) == MEASUREMENT_INVALIDATED);
    assert_unavailable(sample);
    assert(measurement_step(&meter, 54000000, link, NULL, &sample) == MEASUREMENT_SECOND);
    for (int i = 55; i <= 90; ++i) sample = steady_second(&meter, link, i);
    assert(sample.ready && !sample.link.dns_active);

    ++link.epoch;
    link.connected = false;
    assert(measurement_step(&meter, 90100000, link, NULL, &sample) == MEASUREMENT_INVALIDATED);
    assert_unavailable(sample);
    for (int i = 91; i <= 100; ++i) {
        assert(measurement_step(&meter, i * INT64_C(1000000), link, NULL, &sample) == MEASUREMENT_SECOND);
        assert_unavailable(sample);
    }
    ++link.epoch;
    link.connected = link.dns_active = true;
    assert(measurement_step(&meter, 100000001, link, NULL, &sample) == MEASUREMENT_INVALIDATED);
    measurement_frame_t old = {.epoch = home.epoch, .bin = 500};
    assert(measurement_step(&meter, 100001000, link, &old, &sample) == MEASUREMENT_WAIT);
    old.epoch = link.epoch;
    --old.bin;
    assert(measurement_step(&meter, 100002000, link, &old, &sample) == MEASUREMENT_WAIT);
    for (int i = 101; i <= 135; ++i) {
        sample = steady_second(&meter, link, i);
        assert(sample.counts.received == 10);
        assert(sample.ready == (i >= 100 + WALK_SECONDS + RECOVERY_STABLE_SECONDS));
    }
    // Resume after a long scheduler stall without replaying days of empty bins.
    int64_t day = INT64_C(86400000000);
    assert(measurement_step(&meter, day - 1000000, link, &old, &sample) == MEASUREMENT_INVALIDATED);
    assert_unavailable(sample);
    assert(measurement_step(&meter, day - 150000, link, NULL, &sample) == MEASUREMENT_SECOND);
    assert_unavailable(sample);
    assert(measurement_step(&meter, day, link, NULL, &sample) == MEASUREMENT_SECOND);
    assert_unavailable(sample);
    for (int i = 1; i <= 35; ++i) {
        sample = steady_second(&meter, link, 86400 + i);
        assert(sample.ready == (i >= WALK_SECONDS + RECOVERY_STABLE_SECONDS));
    }
    puts("Recovery passed: short and sustained CSI loss, DNS/ping transition, reconnect, stale queue, long stall.");
}

int main(void)
{
    csi_selection_tests();
    csi_profile_tests(CSI_HOME_PING);
    csi_profile_tests(CSI_HOME_DNS);
    csi_profile_tests(CSI_DIRECT_PING);
    home_rate_recovery_test();
    motion_detector_tests();
    headless_and_reader_tests();
    dashboard_traffic_test(home);
    dashboard_traffic_test((measurement_link_t){.epoch=1, .has_ip=true, .connected=true, .direct=true});
    recovery_window_tests();
    brief_stream_loss_tests();
    outage_tests();
    return 0;
}
