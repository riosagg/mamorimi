/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "calibration.h"
#include "measurement_fixture.h"
#include "debug_log.h"
#include "detection_history.h"
#include <assert.h>
#include <stdio.h>

static const thresholds_t saved = {.walk=110,.motion=120,.breath=150};
static calibration_t job;
static measurement_snapshot_t s;
static const detection_t quiet = {.walk=40,.motion=60,.breath=-1};
static const detection_t walking = {.walk=85,.motion=90,.walk_support=50,.motion_support=45,.breath=-1};

static void start(void)
{
    job = (calibration_t){0};
    s = (measurement_snapshot_t){.second=100, .link={.connected=true,.epoch=1}, .valid=true,
        .detection=quiet,.profile={.channel=1,.length=128,.mode=1,.rate=3},.threshold_revision=7};
    assert(!calibration_start(&job, 0, 100, &s, saved));
    assert(calibration_start(&job, 22, 100, &s, saved));
    assert(!calibration_start(&job, 23, 101, &s, saved));
    assert(!calibration_walk(&job, 22, 101, false));
    assert(!calibration_cancel(&job, 23));
}

static void tick(unsigned n, bool valid, detection_t d)
{
    for (unsigned i=0; i<n; ++i) {
        s.second++;
        s.valid=valid;
        s.detection=d;
        bool active=calibration_active(&job);
        assert(calibration_tick(&job,&s)==active);
    }
}

static void prepared(void)
{
    start();
    // No browser polling during the entire empty-room measurement.
    tick(30,false,walking);
    assert(job.status.phase==CAL_WARMUP);
    tick(30,false,walking);
    assert(job.status.phase==CAL_QUIET);
    tick(60,true,quiet);
    assert(job.status.phase==CAL_CONFIRM && !job.status.streak);
    tick(29,true,quiet);
    assert(job.status.phase==CAL_CONFIRM && job.status.streak==29);
    tick(1,true,quiet);
    assert(job.status.phase==CAL_WAIT && job.status.remaining==600);
    assert(job.status.candidate.walk==50 && job.status.candidate.motion==75);
}

static void begin_move(bool rest)
{
    tick(90,true,walking);
    assert(!calibration_walk(&job, 25, s.second, rest));
    assert(calibration_walk(&job, 22, s.second, rest));
    assert(!calibration_walk(&job, 22, s.second, rest));
    assert(!calibration_skip_rest(&job, 22, s.second));
    tick(10,true,walking);
    assert(job.status.phase==CAL_MOVE && !job.status.detected);
}

static void to_move(void)
{
    prepared();
    begin_move(false);
}

static void to_cross(void)
{
    assert(job.status.phase==CAL_PREP_CROSS);
    tick(10,true,walking);
    assert(job.status.phase==CAL_CROSS);
}

static void recommendations(void)
{
    thresholds_t next;
    to_move();
    // A late placement, one surge at a block boundary and a crossing in
    // another room must not validate everyday motion.
    tick(3,true,walking);
    tick(16,true,quiet);
    tick(2,true,walking);
    tick(39,true,quiet);
    assert(job.status.move_parts==1);
    to_cross();
    tick(60,true,walking);
    assert(job.status.phase==CAL_RESULT && job.status.detected==DETECT_WALK);
    assert(!calibration_selection(&job,22,3,saved,&next));
    assert(calibration_selection(&job,22,1,saved,&next) && next.motion==120);
    assert(!calibration_check(&job,1300,s.link,7));
    assert(job.status.reason==CAL_TIMEOUT);

    to_move();
    tick(20,true,walking);
    tick(20,true,quiet);
    tick(20,true,walking);
    assert(job.status.move_parts==2);
    to_cross();
    tick(59,true,walking);
    assert(job.status.phase==CAL_CROSS && job.status.remaining==1);
    assert(!calibration_selection(&job,22,3,saved,&next));
    tick(1,true,quiet);
    assert(job.status.phase==CAL_RESULT && job.status.detected==3);
    assert(job.status.valid==180);
    assert(!calibration_selection(&job,23,3,saved,&next));
    assert(!calibration_selection(&job,22,0,saved,&next));
    assert(!calibration_selection(&job,22,4,saved,&next));
    for (unsigned mask=1; mask<=3; ++mask) {
        assert(calibration_selection(&job,22,mask,saved,&next));
        assert(next.walk==(mask & 1 ? 67 : 110));
        assert(next.motion==(mask & 2 ? 82 : 120));
        assert(next.breath==saved.breath);
    }
    assert(!calibration_check(&job,s.second,s.link,8));
    assert(job.status.reason==CAL_CHANGED && !calibration_selection(&job,22,1,saved,&next));
    assert(calibration_cancel(&job,22));
    assert(job.status.phase==CAL_IDLE && !job.status.id);

    // Passing only the activity phase never approves crossing. A single
    // late pickup cannot change that. Keep settings already inside the gap.
    detection_t strong={.walk=200,.motion=200,.walk_support=100,.motion_support=60,.breath=-1};
    to_move();
    tick(60,true,strong);
    to_cross();
    tick(59,true,quiet);
    tick(1,true,strong);
    assert(job.status.detected==DETECT_MOTION && job.status.candidate.motion==120);
    assert(!calibration_selection(&job,22,3,saved,&next));
    to_move();
    strong.walk_support=strong.motion_support=0;
    tick(60,true,strong);
    to_cross();
    tick(60,true,strong);
    assert(job.status.detected==(IMPROVED_DETECTION?0:3));
    to_move();
    tick(60,true,quiet);
    to_cross();
    tick(19,true,quiet);
    tick(5,true,walking); // One crossing straddling the block boundary.
    tick(36,true,quiet);
    assert(!job.status.detected && job.status.cross_parts==1);
}

static const detection_t periodic={.walk=40,.motion=60,.recent_walk=40,.breath=100,
    .breaths_tenths=120,.concentration=85};

static void start_rest(detection_t baseline)
{
    start();
    tick(60,true,quiet);
    tick(10,true,periodic); // Window still contains departure, must be ignored.
    tick(50,true,baseline);
    tick(30,true,quiet);
    assert(job.status.phase==CAL_WAIT);
    begin_move(true);
    tick(60,true,walking);
    to_cross();
    tick(60,true,walking);
    assert(job.status.phase==CAL_REST && job.status.remaining==120);
    tick(60,true,periodic);
    assert(!job.status.rest_valid && !job.status.rest_hits);
}

static void rest_checks(void)
{
    thresholds_t next;
    detection_t baseline=periodic;
    baseline.breath=20;
    start_rest(baseline);
    assert(job.status.quiet_breath==50 && job.status.candidate.breath==26);
    tick(59,true,periodic);
    assert(!calibration_selection(&job,22,7,saved,&next));
    tick(1,true,periodic);
    assert(job.status.rest_hits==52 && job.status.rest_valid==60);
    assert(job.status.phase==CAL_RESULT && job.status.detected==7);
    for (unsigned mask=1;mask<=7;++mask) {
        assert(calibration_selection(&job,22,mask,saved,&next));
        assert(next.walk==(mask & DETECT_WALK ? 67 : 110));
        assert(next.motion==(mask & DETECT_MOTION ? 82 : 120));
        assert(next.breath==(mask & DETECT_BREATH ? 63 : 150));
    }
    assert(!calibration_selection(&job,22,8,saved,&next));
    start_rest(periodic); // Same fan-like signal in both phases.
    tick(60,true,periodic);
    assert(job.status.detected==3);
    start_rest(quiet); // No baseline spectrum.
    tick(60,true,periodic);
    assert(job.status.detected==3 && !(job.status.eligible&4));
    start_rest(baseline);
    detection_t blocked=periodic;
    blocked.recent_walk=80; // Allowed by old crossing limit but not the new one.
    tick(60,true,blocked);
    assert(!job.status.rest_valid && job.status.detected==3);
    start_rest(baseline);
    tick(13,false,quiet);
    tick(47,true,periodic);
    assert(job.status.phase==CAL_RESULT && job.status.detected==3);
    start_rest(baseline);
    tick(30,true,periodic);
    detection_t weak=periodic;
    weak.concentration=50;
    tick(30,true,weak);
    assert(job.status.rest_hits==26 && job.status.detected==3);
    // A pattern that only exceeds the quiet floor does not validate the
    // actual recommendation (63) fitted to the first 30 seconds.
    start_rest(baseline);
    tick(30,true,periodic);
    weak=periodic;
    weak.breath=50;
    tick(30,true,weak);
    assert(job.status.detected==3 && job.status.candidate.breath==150);
    start_rest(baseline);
    assert(!calibration_skip_rest(&job,23,s.second));
    assert(calibration_skip_rest(&job,22,s.second));
    assert(!job.status.rest && job.status.phase==CAL_RESULT);
    assert(!calibration_selection(&job,22,4,saved,&next));
    assert(calibration_selection(&job,22,3,saved,&next) && next.breath==150);
}

static void quality(void)
{
    start();
    tick(60,true,walking);
    tick(4,false,quiet);
    tick(56,true,quiet);
    assert(job.status.reason==CAL_QUALITY);
    start();
    tick(60,true,walking);
    tick(57,true,quiet);
    tick(3,false,quiet);
    tick(14,true,quiet);
    tick(1,false,quiet);
    tick(30,true,quiet);
    assert(job.status.phase==CAL_WAIT);
    tick(600,true,quiet);
    assert(job.status.reason==CAL_TIMEOUT && !calibration_walk(&job,22,s.second,false));
    start();
    tick(120,true,quiet);
    tick(15,true,quiet);
    tick(1,false,quiet);
    tick(29,true,quiet);
    assert(job.status.reason==CAL_QUALITY);
    start();
    tick(116,true,quiet);
    tick(4,true,walking);
    assert(job.status.reason==CAL_NOISY);
    start();
    tick(119,true,quiet);
    tick(1,true,(detection_t){.walk=4000,.motion=60});
    assert(job.status.eligible==DETECT_MOTION);
    to_move();
    tick(60,true,quiet);
    to_cross();
    tick(60,true,quiet);
    assert(job.status.phase==CAL_RESULT && !job.status.detected);
    to_move();
    tick(3,false,quiet);
    tick(57,true,walking);
    to_cross();
    tick(3,false,quiet);
    tick(57,true,walking);
    assert(job.status.phase==CAL_RESULT && job.status.valid==174 &&
           job.status.missing==6 && job.status.longest_gap==3);
    to_move();
    tick(3,false,quiet);
    tick(1,true,walking);
    tick(1,false,quiet);
    assert(job.status.reason==CAL_QUALITY && !job.status.detected);
    to_move();
    tick(1,true,walking);
    s.second+=5; // A scheduler stall must not shorten the test.
    tick(1,true,walking);
    assert(job.status.reason==CAL_QUALITY && job.status.longest_gap==4);
}

static void interrupted(void)
{
    prepared();
    s.link.connected=false;
    tick(1,false,quiet);
    assert(job.status.reason==CAL_CONNECTION);
    prepared();
    ++s.link.epoch;
    tick(1,true,quiet);
    assert(job.status.reason==CAL_CONNECTION);
    prepared();
    s.link.dns_active=true;
    tick(1,true,quiet);
    assert(job.status.reason==CAL_CONNECTION);
    prepared();
    s.profile.channel=6;
    tick(1,true,quiet);
    assert(job.status.reason==CAL_CONNECTION);
    prepared();
    ++s.threshold_revision;
    tick(1,true,quiet);
    assert(job.status.reason==CAL_CHANGED);
    to_move();
    assert(calibration_cancel(&job,22));
    tick(120,true,walking);
    assert(job.status.phase==CAL_IDLE && job.status.detected==0);
}

static void isolated_from_monitoring(void)
{
    measurement_t m={0};
    debug_log_t *log=debug_log_create(100,1);
    assert(log);
    static detection_history_t history;
    notification_rules_t rules={0};
    notification_config_t cfg={.enabled=1,.quiet_minutes=1,.signals=DETECT_WALK};
    start();
    for (unsigned i=0;i<120;++i) {
        tick(1,true,i<60?walking:quiet);
        s.calibrating=true;
        s.counts.accepted=10;
        measurement_decide(&m,&s,saved,7);
        assert(!s.signals.walk && !s.signals.motion && !s.signals.breath);
        detection_history_record(&history,s.second,true,s.signals.walk,s.signals.motion,s.signals.breath);
        notification_rules_step(&rules,&cfg,1730000000+s.second,s.second,
                                s.signals.walk,s.signals.breath,s.signals.motion,false);
        debug_log_record(log,&s,saved,90000, (idle_diagnostics_t){0});
    }
    assert(!rules.counts.walk && !rules.counts.quiet_valid && !rules.counts.streak);
    detection_summary_t report;
    detection_history_read(&history,s.second,&report);
    assert(!report.count[0] && !report.count[1] && !report.count[2]);
    debug_export_t view;
    assert(debug_log_snapshot(log,&view));
    assert(view.oldest.frames==600 && !view.oldest.valid[0] && view.oldest.walk_mean==UINT16_MAX);
    debug_log_destroy(log);
    s.calibrating=false;
    s.detection=(detection_t){.walk=300,.walk_support=120,.motion=250,.motion_support=70,.breath=200};
    ++s.second;
    measurement_decide(&m,&s,saved,7);
    assert(!s.signals.walk && !s.signals.motion && !s.signals.breath);
    s.second+=3;
    s.detection=(detection_t){.walk=300,.walk_support=120,.motion=250,.motion_support=70,.breath=200};
    measurement_decide(&m,&s,saved,7);
    assert(s.signals.walk==SIGNAL_DETECTED && s.signals.motion==SIGNAL_DETECTED && !s.signals.breath);
}

// Feed LLTF frames through the real selector, filters, scoring and candidate decision.
// End with a large change still in the rolling windows to exercise the hand-off.
static void capture_trial(bool direct, bool active)
{
    measurement_link_t link={.epoch=5,.connected=true,.direct=direct};
    measurement_t meter;
    start_measurement(&meter, link);
    measurement_frame_t frame={.epoch=5,.profile={.length=125,.channel=6,.mode=1,.rate=7}};
    job=(calibration_t){0};
    for (int64_t second=1;second<=375;++second) {
        // Before each scored minute, change the signal only in the last
        // second of preparation. No motion or crossing should leak through.
        bool change = second==200 || second==270 ||
            (active && (second==215 || second==245 || second==285 || second==330));
        int64_t end=second*INT64_C(1000000);
        for (int i=0;i<10;++i) {
            int64_t t=end-990000+i*100000;
            frame.bin=t/MEASUREMENT_BIN_US;
            for (int k=0;k<CSI_BYTES;k+=2) frame.lltf[k]=20;
            int value=change ? 55 : 19+(int)(frame.bin%3);
            frame.lltf[4]=frame.lltf[10]=frame.lltf[16]=value;
            assert(measurement_step(&meter,t,link,&frame,&s)==MEASUREMENT_WAIT);
        }
        assert(measurement_step(&meter,end,link,NULL,&s)==MEASUREMENT_SECOND);
        s.threshold_revision=7;
        s.calibrating=calibration_tick(&job,&s);
        measurement_decide(&meter,&s,saved,7);
        if (second==40) assert(calibration_start(&job,18,second,&s,saved));
        if (second==190) {
            assert(job.status.phase==CAL_WAIT);
            assert(calibration_walk(&job,18,second,false));
        }
        if (second>40 && second<=330) {
            assert(s.calibrating && !s.signals.walk && !s.signals.motion && !s.signals.breath);
        }
        if (second==330) {
            assert(job.status.phase==CAL_RESULT && job.status.detected==(active?3:0));
            assert(job.status.valid==180 && job.status.missing==0);
            assert(job.status.candidate.breath==saved.breath);
        }
        if (second>330) {
            assert(!s.calibrating && s.signals.walk!=SIGNAL_DETECTED && s.signals.motion!=SIGNAL_DETECTED);
            if (second<334) assert(s.signals.walk==SIGNAL_UNKNOWN);
            if (second<371) assert(s.signals.breath==SIGNAL_UNKNOWN);
        }
    }
    assert(s.signals.walk==SIGNAL_QUIET && s.signals.motion==SIGNAL_QUIET);
}

int main(void)
{
    recommendations();
    rest_checks();
    quality();
    interrupted();
    isolated_from_monitoring();
    capture_trial(false,false);
    capture_trial(true,false);
    capture_trial(false,true);
    capture_trial(true,true);
    printf("Calibration verified (improved=%d, %zu bytes).\n", IMPROVED_DETECTION,sizeof(job));
}
