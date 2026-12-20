#include <assert.h>
#include <stdio.h>
#include "notification_rules.h"

static const int64_t midnight = 20000LL * SECONDS_PER_DAY - 9 * 3600;

static notification_result_t sample(notification_rules_t *r, notification_plan_t *p, notification_kind_t kind,
                                    int t, notification_signal_t motion)
{
    return notification_plan_step(r, p, kind, midnight+t, SECONDS_PER_DAY+t,
                                  SIGNAL_QUIET, SIGNAL_UNKNOWN, motion, false);
}

static void independent(void)
{
    notification_plan_t p = notification_plan_default();
    p.hit.enabled = p.idle.enabled = 1;
    p.minutes = 360;
    p.hit.start = p.hit.end = 0;
    assert(notification_plan_check(&p) == PLAN_OK);
    for (int second = 0; second <= 1; ++second) {
        notification_rules_t hit = {0}, idle = {0};
        if (second) { p.hit.start=360; p.hit.end=720; }
        int last = (second ? 540 : 450)*60;
        for (int t=450*60; t<=last+6*3600+10; ++t) {
            notification_signal_t m = (t==450*60 || t==last) ? SIGNAL_DETECTED : SIGNAL_QUIET;
            assert(sample(&hit,&p,NOTICE_HIT,t,m).match == (t==450*60));
            assert(sample(&idle,&p,NOTICE_IDLE,t,m).match == (t==last+6*3600));
        }
    }
    notification_rules_t hit={0}, idle={0};
    p.hit.signals = DETECT_WALK;
    assert(!sample(&hit,&p,NOTICE_HIT,450*60,SIGNAL_DETECTED).match);
    assert(!sample(&idle,&p,NOTICE_IDLE,450*60,SIGNAL_DETECTED).match && !idle.counts.streak);
    p.hit.signals = DETECT_MOTION;
    p.motion = 2;
    for (int i=0;i<5;++i)
        assert(sample(&hit,&p,NOTICE_HIT,451*60+i,i==2?SIGNAL_QUIET:SIGNAL_DETECTED).match == (i==3));
    assert(hit.counts.motion==2);
}

static void pauses(void)
{
    notification_plan_t p = notification_plan_default();
    p.idle.enabled = 1;
    p.idle.exclude_start = 120;
    p.idle.exclude_end = 180;
    notification_rules_t idle={0};
    for (int t=-6*3600+1; t<=19*3600+10; ++t) {
        notification_signal_t motion = t==150*60 ? SIGNAL_DETECTED : t==151*60 ? SIGNAL_UNKNOWN : SIGNAL_QUIET;
        assert(sample(&idle,&p,NOTICE_IDLE,t,motion).match == (t==19*3600));
    }
    p.idle.exclude_start=1380;
    p.idle.exclude_end=60;
    p.minutes=1;
    idle=(notification_rules_t){0};
    for (int t=-3601;t<=3600;++t) {
        notification_signal_t m = t==-3601 || t==3600 ? SIGNAL_QUIET : SIGNAL_DETECTED;
        assert(!sample(&idle,&p,NOTICE_IDLE,t,m).match);
        assert(idle.counts.streak==(t==3600?2U:1U));
    }
    p.hit=p.idle;
    notification_rules_t hit={0};
    assert(!sample(&hit,&p,NOTICE_HIT,-3600,SIGNAL_DETECTED).match);
    assert(!sample(&hit,&p,NOTICE_HIT,0,SIGNAL_DETECTED).match);
    assert(!sample(&hit,&p,NOTICE_HIT,3600,SIGNAL_DETECTED).match);
    assert(!sample(&hit,&p,NOTICE_HIT,3601,SIGNAL_QUIET).match);
    assert(sample(&hit,&p,NOTICE_HIT,3602,SIGNAL_DETECTED).match);
    p.idle.start=22*60; p.idle.end=6*60;
    p.minutes=360; assert(notification_plan_check(&p)==PLAN_OK);
    p.minutes=361; assert(notification_plan_check(&p)==PLAN_TOO_LONG);
    p.idle.start=1410; p.idle.end=30; assert(notification_plan_check(&p)==PLAN_EMPTY_WINDOW);
    p.idle.start=60; p.idle.end=0; p.minutes=1320; assert(notification_plan_check(&p)==PLAN_OK);
    ++p.minutes; assert(notification_plan_check(&p)==PLAN_TOO_LONG);
    p.idle.end=p.idle.start=0; p.minutes=4321; assert(notification_plan_check(&p)==PLAN_BAD_VALUE);
    p.minutes=4320; p.idle.signals=0; assert(notification_plan_check(&p)==PLAN_NO_SIGNALS);
}

static void breaks(void)
{
    notification_plan_t p=notification_plan_default();
    p.idle.enabled=1; p.minutes=1;
    notification_rules_t r={0};
    for (int t=0;t<=305;++t) {
        notification_signal_t m = t==60 ? SIGNAL_DETECTED : t==121 ? SIGNAL_UNKNOWN : SIGNAL_QUIET;
        notification_result_t result=notification_plan_step(&r,&p,NOTICE_IDLE,midnight+t,SECONDS_PER_DAY+t,
            SIGNAL_QUIET,SIGNAL_UNKNOWN,m,t==182);
        // A single unknown second at 121 must not rearm the alert.
        assert(result.match == (t==59 || t==120 || t==242));
    }
    assert(!sample(&r,&p,NOTICE_IDLE,400,SIGNAL_QUIET).match && r.counts.streak==124);
    p.idle.enabled=0;
    assert(!sample(&r,&p,NOTICE_IDLE,401,SIGNAL_QUIET).match && !r.active);
}

static void gap_limits(void)
{
    notification_plan_t p = notification_plan_default();
    p.idle.enabled = p.hit.enabled = 1;
    p.hit.start = p.hit.end = 0;
    p.minutes = 1;
    const notification_observation_t missing = {.phase=OBS_MISSING};
    const notification_observation_t warming = {.walk=SIGNAL_QUIET, .motion=SIGNAL_QUIET, .phase=OBS_RECOVERING};
    // 59 quiet seconds, then pause across midnight. Only the 301st
    // unqualified second breaks the streak, including any recovery.
    const struct { int lost, held, reset; } cases[] = {
        {1,1,0}, {16,16,0}, {26,55,0}, {270,300,0}, {300,300,0},
        {301,301,301}, {271,301,301}, {1,350,301}, {600,630,301},
    };
    for (unsigned k=0; k<sizeof(cases)/sizeof(*cases); ++k) {
        notification_rules_t r={0};
        int start = -5, hold = cases[k].held;
        for (int t=start-59; t<start; ++t) assert(!sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match);
        for (int i=1; i<=hold; ++i) {
            int t=start+i-1;
            notification_observation_t input = i<=cases[k].lost ? missing : warming;
            notification_result_t e = notification_plan_observe(&r,&p,NOTICE_IDLE,midnight+t,
                SECONDS_PER_DAY+t,input,false);
            bool reset = cases[k].reset && i>=cases[k].reset;
            assert(!e.match && e.idle.gap_reset==(i==cases[k].reset));
            assert(e.idle.missing==(i<=cases[k].lost));
            assert(e.idle.interrupted_streak==(i==cases[k].reset ? 59U : 0U));
            unsigned reason = i<=cases[k].lost ? IDLE_RESET_GAP : IDLE_RESET_RECOVERY;
            assert(e.idle.reset_reasons==(i==cases[k].reset ? reason : 0));
            assert(e.idle.held_seconds==(reset && i>cases[k].reset ? 0 : i));
            assert(r.counts.streak==(reset?0U:59U));
        }
        for (int i=0; i<65; ++i) {
            bool due = i==(cases[k].reset?59:0);
            assert(sample(&r,&p,NOTICE_IDLE,start+hold+i,SIGNAL_QUIET).match==due);
        }
    }
    // Brief missing selected signals pause the timer but do not rearm
    // a notice. A longer gap allows a fresh notice after 60 new quiet seconds.
    notification_rules_t r={0};
    for (int t=0; t<60; ++t) assert(sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==(t==59));
    for (int t=60; t<360; ++t) assert(!sample(&r,&p,NOTICE_IDLE,t,SIGNAL_UNKNOWN).match);
    assert(!sample(&r,&p,NOTICE_IDLE,360,SIGNAL_QUIET).match && r.counts.streak==61 && r.streak_notified);
    for (int t=361; t<=661; ++t) assert(sample(&r,&p,NOTICE_IDLE,t,SIGNAL_UNKNOWN).idle.gap_reset==(t==661));
    for (int t=662; t<722; ++t) assert(sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==(t==721));

    // Raw activity while recovering must break idle without arming a hit.
    notification_observation_t moving = warming;
    moving.motion = SIGNAL_DETECTED;
    notification_rules_t hit = {0};
    assert(!notification_plan_observe(&hit,&p,NOTICE_HIT,midnight+722,SECONDS_PER_DAY+722,moving,false).match);
    assert(!hit.counts.motion && !hit.counts.motion_valid);
    notification_result_t e = notification_plan_observe(&r,&p,NOTICE_IDLE,midnight+722,SECONDS_PER_DAY+722,moving,false);
    assert(!e.match && !e.idle.gap_reset && !r.counts.streak && !r.streak_notified);
    for (int t=723; t<783; ++t) assert(sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==(t==782));

    // Repeated gaps, link changes and warm-up share one deadline.
    for (int i=1; i<=301; ++i) {
        int t=782+i;
        notification_observation_t input = i%3 ? warming : missing;
        if (i==115) input.phase=OBS_DISCONNECTED;
        if (i==116) input.phase=OBS_RECONNECTED;
        e = notification_plan_observe(&r,&p,NOTICE_IDLE,midnight+t,SECONDS_PER_DAY+t,input,false);
        assert(!e.match && e.idle.gap_reset==(i==301) && e.idle.held_seconds==i);
    }
    assert(e.idle.interrupted_streak==60 && e.idle.reset_reasons==IDLE_RESET_WIFI_RECOVERY);
    // Missed publications are also gaps, measured by the monotonic clock.
    r=(notification_rules_t){0};
    sample(&r,&p,NOTICE_IDLE,0,SIGNAL_QUIET);
    e=sample(&r,&p,NOTICE_IDLE,301,SIGNAL_QUIET);
    assert(!e.idle.gap_reset && e.idle.held_seconds==300 && r.counts.streak==2);
    e=sample(&r,&p,NOTICE_IDLE,603,SIGNAL_QUIET);
    assert(e.idle.gap_reset && e.idle.held_seconds==301 && e.idle.interrupted_streak==2 && r.counts.streak==1);

    // A scheduled exclusion freezes the timer and ignores activity.
    p.idle.exclude_start=5; p.idle.exclude_end=6;
    r=(notification_rules_t){0};
    sample(&r,&p,NOTICE_IDLE,292,SIGNAL_QUIET);
    for (int t=293; t<300; ++t) sample(&r,&p,NOTICE_IDLE,t,SIGNAL_UNKNOWN);
    for (int t=300; t<360; ++t) sample(&r,&p,NOTICE_IDLE,t,t==320?SIGNAL_DETECTED:SIGNAL_UNKNOWN);
    assert(r.counts.streak==1 && r.idle_gap.held_seconds==7);
    for (int t=360; t<653; ++t) assert(!sample(&r,&p,NOTICE_IDLE,t,SIGNAL_UNKNOWN).idle.gap_reset);
    assert(sample(&r,&p,NOTICE_IDLE,653,SIGNAL_UNKNOWN).idle.gap_reset && !r.counts.streak);
    // The exclusion still applies when the scheduler skips the entire pause.
    for (int extra=0; extra<=1; ++extra) {
        r=(notification_rules_t){0};
        p.idle.exclude_start=1439; p.idle.exclude_end=1;
        sample(&r,&p,NOTICE_IDLE,-211,SIGNAL_QUIET);
        e=sample(&r,&p,NOTICE_IDLE,210+extra,SIGNAL_QUIET);
        assert(e.idle.held_seconds==300+extra && e.idle.gap_reset==extra);
        assert(r.counts.streak==(extra ? 1U : 2U));
    }
    puts("Idle grace verified: 300/301s including recovery, mixed outages, activity, rearm, exclusions and midnight.");
}

static notification_result_t observe(notification_rules_t *r, const notification_plan_t *p, int t,
                                     notification_phase_t phase)
{
    return notification_plan_observe(r, p, NOTICE_IDLE, midnight+t, SECONDS_PER_DAY+t,
                                      (notification_observation_t){.phase=phase}, false);
}

static void exclusion_edges(void)
{
    notification_plan_t p = notification_plan_default();
    p.hit = p.idle = (notification_schedule_t){
        .enabled=1, .signals=DETECT_WALK, .exclude_start=120, .exclude_end=180,
    };
    for (int repeat=0; repeat<=1; ++repeat) {
        p.repeat_minutes = repeat;
        for (int ongoing=0; ongoing<=1; ++ongoing) {
            notification_rules_t hit={0};
            p.walk = ongoing ? 1 : 2;
            for (int t=7198; t<=10808; ++t) {
                bool detected = ongoing ? (t>=10796 && t<=10804) || t==10808 : t==7199 || t==10800;
                bool matched = notification_plan_step(&hit,&p,NOTICE_HIT,midnight+t,SECONDS_PER_DAY+t,
                    detected ? SIGNAL_DETECTED : SIGNAL_QUIET,SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,false).match;
                assert(matched == (t==(ongoing ? 10808 : 10800)));
            }
            assert(hit.counts.walk == p.walk);
        }
    }
    p.hit.exclude_start=1380;
    p.hit.exclude_end=0;
    p.repeat_minutes=0;
    p.walk=1;
    notification_rules_t overnight={0};
    for (int t=-2; t<=2; ++t) {
        notification_signal_t w=t==1 ? SIGNAL_QUIET : SIGNAL_DETECTED;
        assert(notification_plan_step(&overnight,&p,NOTICE_HIT,midnight+t,SECONDS_PER_DAY+t,
                                     w,SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,false).match==(t==2));
    }
    const int reconnects[]={10760,10799,10801};
    for (int prior=0; prior<=15; prior+=15) {
        for (unsigned i=0; i<sizeof(reconnects)/sizeof(*reconnects); ++i) {
            int back=reconnects[i];
            notification_rules_t idle={0};
            for (int t=5400; t<10800; ++t) {
                if (t>=7200-prior && t<7200) observe(&idle,&p,t,OBS_MISSING);
                else if (t>=10750 && t<back) observe(&idle,&p,t,OBS_DISCONNECTED);
                else if (t==back) observe(&idle,&p,t,OBS_RECONNECTED);
                else if (t>back && t<back+30) observe(&idle,&p,t,OBS_RECOVERING);
                else sample(&idle,&p,NOTICE_IDLE,t,SIGNAL_QUIET);
            }
            assert(idle.idle_gap.held_seconds==prior);
            if (back==10760) {
                // The link is already stable. Keep the original CSI budget.
                for (int i=prior; i<=300; ++i)
                    assert(observe(&idle,&p,10800+i-prior,OBS_MISSING).idle.gap_reset==(i==300));
            } else {
                for (int t=10800; t<10832; ++t) {
                    notification_phase_t phase=t<back ? OBS_DISCONNECTED : t==back ? OBS_RECONNECTED :
                                               t<10803 ? OBS_MISSING : OBS_RECOVERING;
                    idle_diagnostics_t d=observe(&idle,&p,t,phase).idle;
                    assert(!d.gap_reset && d.held_seconds==prior+t-10799);
                }
                assert(sample(&idle,&p,NOTICE_IDLE,10832,SIGNAL_QUIET).idle.streak_seconds==1801U-prior);
            }
        }
    }
}

static void wifi_limits(void)
{
    notification_plan_t p = notification_plan_default();
    p.idle.enabled = 1;
    p.minutes = 1;
    // Midnight and reconnection must preserve the original deadline.
    const struct { int down, held, reset; unsigned reason; } cases[] = {
        {180,210,0,0}, {181,211,0,0}, {270,300,0,0}, {301,330,301,IDLE_RESET_WIFI},
        {270,301,301,IDLE_RESET_WIFI_RECOVERY}, {1,301,301,IDLE_RESET_WIFI_RECOVERY},
        {300,301,301,IDLE_RESET_WIFI_RECOVERY}, {3,33,0,0}, {620,650,301,IDLE_RESET_WIFI},
    };
    for (unsigned k=0; k<sizeof(cases)/sizeof(*cases); ++k) {
        notification_rules_t r = {0};
        for (int t=-63; t<=-5; ++t) assert(!sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match);
        for (int i=1; i<=cases[k].held; ++i) {
            int back = i-cases[k].down;
            notification_phase_t phase = back<=0 ? OBS_DISCONNECTED : back==1 ? OBS_RECONNECTED :
                                         back<=20 ? OBS_MISSING : OBS_RECOVERING;
            notification_result_t e = observe(&r,&p,i-5,phase);
            bool timeout = i==cases[k].reset;
            bool lost = cases[k].reset && i>=cases[k].reset;
            assert(!e.match && e.idle.gap_reset==timeout);
            assert(e.idle.interrupted_streak==(timeout ? 59U : 0U));
            assert(e.idle.reset_reasons==(timeout ? cases[k].reason : 0));
            assert(e.idle.held_seconds==(lost && !timeout ? 0 : i));
            assert(e.idle.streak_seconds==(lost ? 0U : 59U));
        }
        int t = cases[k].held-4;
        bool reset = cases[k].reset!=0;
        assert(sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==!reset);
        assert(r.counts.streak==(reset ? 1U : 60U));
        observe(&r,&p,t+1,OBS_DISCONNECTED);
        observe(&r,&p,t+2,OBS_RECONNECTED);
        assert(!sample(&r,&p,NOTICE_IDLE,t+3,SIGNAL_QUIET).match && r.streak_notified==!reset);
    }

    notification_rules_t r = {0};
    sample(&r,&p,NOTICE_IDLE,0,SIGNAL_QUIET);
    for (int t=1; t<=90; ++t) observe(&r,&p,t,OBS_DISCONNECTED);
    observe(&r,&p,91,OBS_RECONNECTED);
    // A second outage cannot renew the allowance during the same pause.
    for (int t=92; t<=300; ++t) assert(!observe(&r,&p,t,OBS_DISCONNECTED).idle.gap_reset);
    assert(observe(&r,&p,301,OBS_DISCONNECTED).idle.reset_reasons==IDLE_RESET_WIFI);
    r=(notification_rules_t){0};
    sample(&r,&p,NOTICE_IDLE,183,SIGNAL_QUIET);
    observe(&r,&p,184,OBS_DISCONNECTED);
    assert(observe(&r,&p,364,OBS_RECONNECTED).idle.held_seconds==181);
    notification_observation_t hit = {.motion=SIGNAL_DETECTED, .phase=OBS_RECOVERING};
    idle_diagnostics_t idle = notification_plan_observe(&r,&p,NOTICE_IDLE,midnight+365,
                                  SECONDS_PER_DAY+365,hit,false).idle;
    assert(!idle.gap_reset && !r.counts.streak && idle.reset_reasons==IDLE_RESET_ACTIVITY);

    // Excluded time neither consumes the budget nor breaks the streak.
    p.idle.exclude_start=120; p.idle.exclude_end=180;
    r=(notification_rules_t){0};
    sample(&r,&p,NOTICE_IDLE,7199,SIGNAL_QUIET);
    for (int t=7200; t<10800; ++t) {
        notification_phase_t phase = t<8300 || t>=10740 ? OBS_DISCONNECTED : OBS_READY;
        idle = observe(&r,&p,t,phase).idle;
        assert(!idle.held_seconds && !idle.gap_reset && idle.streak_seconds==1);
    }
    for (int t=10800; t<11100; ++t) assert(!observe(&r,&p,t,OBS_DISCONNECTED).idle.gap_reset);
    assert(observe(&r,&p,11100,OBS_DISCONNECTED).idle.reset_reasons==IDLE_RESET_WIFI);

    // Loss and warm-up completed inside the excluded hour cost nothing.
    r=(notification_rules_t){0};
    sample(&r,&p,NOTICE_IDLE,7199,SIGNAL_QUIET);
    for (int t=7200; t<10800; ++t) {
        if (t<10740) observe(&r,&p,t,OBS_DISCONNECTED);
        else if (t<10799) observe(&r,&p,t,OBS_RECOVERING);
        else sample(&r,&p,NOTICE_IDLE,t,SIGNAL_DETECTED);
    }
    assert(sample(&r,&p,NOTICE_IDLE,10800,SIGNAL_QUIET).idle.streak_seconds==2);
    for (int t=10801; t<=11101; ++t) {
        idle=observe(&r,&p,t,OBS_MISSING).idle;
        assert(idle.gap_reset==(t==11101) && idle.interrupted_streak==(t==11101 ? 2U : 0U));
        if (t==11101) assert(idle.reset_reasons==IDLE_RESET_GAP);
    }

    // A daily reconnect must not prevent a 72-hour alert from ever firing.
    p.idle.exclude_start=p.idle.exclude_end=0;
    p.minutes=72*60;
    r=(notification_rules_t){0};
    for (int t=1; t<=3*SECONDS_PER_DAY+3*90+1; ++t) {
        int second = t % SECONDS_PER_DAY;
        if (second>=7200 && second<7290) {
            notification_phase_t phase = second<7260 ? OBS_DISCONNECTED : OBS_RECOVERING;
            assert(!observe(&r,&p,t,phase).match);
        } else {
            assert(sample(&r,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==(t==3*SECONDS_PER_DAY+3*90));
        }
    }
    puts("Wi-Fi grace verified: 300/301s including recovery, repeated loss, exclusions, recovery activity and 72h.");
}

static void comparison(void)
{
    // Original v2 regression: a single fired flag cannot deliver both notices.
    for (unsigned all=0;all<=1;++all) {
        notification_config_t old={.enabled=1,.signals=DETECT_MOTION,.motion_count=1,
                                   .streak_minutes=360,.all=all};
        notification_plan_t p;
        assert(notification_plan_import(&old,&p));
        notification_rules_t r={0};
        for (int t=0;t<=21600;++t) {
            notification_result_t result=notification_rules_step(&r,&old,midnight+450*60+t,t,
                SIGNAL_UNKNOWN,SIGNAL_UNKNOWN,t?SIGNAL_QUIET:SIGNAL_DETECTED,false);
            assert(result.match==(t==(all?21600:0)));
        }
    }
    notification_plan_t p;
    notification_config_t old={.enabled=1,.signals=DETECT_MOTION,.streak_minutes=360};
    assert(notification_plan_import(&old,&p)); // can now rearm the same day
    old.streak_minutes=0; old.motion_count=3;
    assert(!notification_plan_import(&old,&p) && p.motion==3 && p.hit.enabled && !p.idle.enabled);
    old.enabled=0;
    assert(!notification_plan_import(&old,&p) && !p.hit.enabled && !p.idle.enabled);
}

static void reverse_and_boundaries(void)
{
    notification_plan_t p=notification_plan_default();
    p.hit.enabled=p.idle.enabled=1;
    p.hit.start=p.hit.end=0;
    p.minutes=1;
    notification_rules_t hit={0},idle={0};
    for(int t=0;t<=121;++t) {
        notification_signal_t m=t==61?SIGNAL_DETECTED:SIGNAL_QUIET;
        assert(sample(&idle,&p,NOTICE_IDLE,t,m).match==(t==59||t==121));
        assert(sample(&hit,&p,NOTICE_HIT,t,m).match==(t==61));
    }
    // A gap after a fired alert must re-arm the next valid interval.
    for(int t=423;t<483;++t) assert(sample(&idle,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==(t==482));
    p.hit.exclude_start=1380; p.hit.exclude_end=60;
    hit=(notification_rules_t){0};
    assert(sample(&hit,&p,NOTICE_HIT,-3601,SIGNAL_DETECTED).match);
    assert(!sample(&hit,&p,NOTICE_HIT,-3600,SIGNAL_DETECTED).match);
    p.minutes=4320;
    idle=(notification_rules_t){0};
    for (int t=1;t<=4*SECONDS_PER_DAY;++t)
        assert(sample(&idle,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match==(t==259200));
    p.minutes=1440;
    idle=(notification_rules_t){0};
    for (int t=-6*3600+1;t<=SECONDS_PER_DAY+150*60;++t) {
        notification_signal_t m=t==150*60?SIGNAL_DETECTED:SIGNAL_QUIET;
        assert(sample(&idle,&p,NOTICE_IDLE,t,m).match==(t==SECONDS_PER_DAY+150*60));
    }
    // Noon reset for a restricted interval, even on the same day.
    p.idle.start=360; p.idle.end=720;
    idle=(notification_rules_t){0};
    p.minutes=1;
    for(int t=720*60-20;t<=720*60;++t)
        assert(!sample(&idle,&p,NOTICE_IDLE,t,SIGNAL_QUIET).match);
    assert(!idle.active && !idle.counts.streak);
    assert(!sample(&idle,&p,NOTICE_IDLE,SECONDS_PER_DAY+360*60,SIGNAL_QUIET).match);
    assert(idle.counts.streak==1);
}

static void repeat_hits(void)
{
    notification_plan_t p = notification_plan_default();
    p.hit.enabled = p.idle.enabled = 1;
    p.hit.start = p.hit.end = 0;
    p.minutes = 1;
    assert(!p.repeat_minutes);
    p.repeat_minutes = MAX_REPEAT_MINUTES+1;
    assert(notification_plan_check(&p) == PLAN_BAD_VALUE);
    p.repeat_minutes = MAX_REPEAT_MINUTES;
    assert(notification_plan_check(&p) == PLAN_OK);
    p.repeat_minutes = 1;
    notification_rules_t hit = {0}, idle = {0};
    // The wait spans JST midnight. Neither an old episode, a brief loss
    // nor activity beginning during the wait may produce a deferred alert.
    for (int t=-10; t<240; t++) {
        notification_signal_t m = t==-10 || t==20 || (t>=49 && t<=60) || t==65 || t==125
                                    ? SIGNAL_DETECTED : SIGNAL_QUIET;
        if (t==51) m=SIGNAL_UNKNOWN;
        assert(sample(&hit,&p,NOTICE_HIT,t,m).match == (t==-10 || t==65 || t==125));
        assert(sample(&idle,&p,NOTICE_IDLE,t,m).match == (t==185));
    }
    hit=(notification_rules_t){0};
    p.motion=2;
    for (int t=0;t<135;t++) {
        bool on = t==0 || t==2 || t==10 || t==60 || t==62 || t==66 || t==132;
        assert(sample(&hit,&p,NOTICE_HIT,t,on?SIGNAL_DETECTED:SIGNAL_QUIET).match == (t==2 || t==66));
    }
    assert(hit.counts.motion==1);
    // All signal types share the wait. A pause can end after the interval.
    hit=(notification_rules_t){0};
    p.motion=1;
    p.hit.exclude_start=1;
    p.hit.exclude_end=3;
    for(int t=0;t<=185;t++) {
        notification_signal_t w=t==1 || t==12 ? SIGNAL_DETECTED : SIGNAL_QUIET;
        notification_signal_t m=t==45 || (t>=100 && t<=181) || t==185 ? SIGNAL_DETECTED : SIGNAL_QUIET;
        bool match=notification_plan_step(&hit,&p,NOTICE_HIT,midnight+t,t,w,SIGNAL_UNKNOWN,m,false).match;
        assert(match==(t==1 || t==185));
    }
    // Elapsed time, not a wall clock resync, controls rearming.
    hit=(notification_rules_t){0};
    assert(sample(&hit,&p,NOTICE_HIT,0,SIGNAL_DETECTED).match);
    assert(!sample(&hit,&p,NOTICE_HIT,1,SIGNAL_QUIET).match);
    assert(!notification_plan_step(&hit,&p,NOTICE_HIT,midnight+500,SECONDS_PER_DAY+2,
                                   SIGNAL_DETECTED,SIGNAL_UNKNOWN,SIGNAL_QUIET,false).match);
}

int main(void)
{
    gap_limits();
    exclusion_edges();
    wifi_limits();
    repeat_hits();
    comparison();
    reverse_and_boundaries();
    independent();
    pauses();
    breaks();
    puts("Independent alerts passed: 07:30 + 13:30, 09:00 + 6h, one alert per window, masks, JST exclusions, midnight, travel and gaps.");
}
