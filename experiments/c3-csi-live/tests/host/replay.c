/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "detection_decision.h"
#include "recovery_state.h"

#include <stdio.h>
#include <stdlib.h>

// Private pipe from replay.py: little-endian frame count per 200 ms, then
// the selected LLTFs. An empty bin advances time without supplying a zero.
int main(int argc, char **argv)
{
    if (argc != 9) return 1;
    detector_init_options(atoi(argv[1]), atoi(argv[2]));
    decision_options_t options = {atoi(argv[3]), atoi(argv[4])};
    thresholds_t limits = {.walk = atoi(argv[5]), .motion = atoi(argv[6]), .breath = atoi(argv[7])};
    decision_state_t state = {0};
    notification_plan_t plan = notification_plan_default();
    plan.idle.enabled = 1;
    plan.idle.signals = atoi(argv[8]);
    plan.minutes = 1;
    notification_rules_t rules = {0};
    recovery_state_t local, monitor;
    recovery_state_init(&local);
    recovery_state_init(&monitor);
    for (unsigned second = 1; ; ++second) {
        unsigned accepted = 0, valid_bins = 0;
        for (unsigned b = 0; b < BINS_PER_SECOND; ++b) {
            int low = getchar();
            if (low == EOF) return b == 0 && !ferror(stdin) ? 0 : 1;
            int high = getchar();
            if (high == EOF) return 1;
            unsigned count = low + (high << 8), before = accepted;
            while (count--) {
                int8_t frame[CSI_BYTES];
                if (fread(frame, 1, sizeof(frame), stdin) != sizeof(frame)) return 1;
                accepted += detector_add_frame(frame);
            }
            valid_bins += accepted != before;
            detector_finish_bin();
        }
        detection_t d = {.walk = -1, .motion = -1, .breath = -1, .recent_walk = -1, .breaths_tenths = -1,
                         .concentration = -1, .walk_support = -1, .motion_support = -1};
        detector_finish_second(accepted ? &d : NULL);
        detection_signals_t s = decision_step(&state, second, &d, limits, 1, options);
        bool ready = recovery_measurement_step(&local, second, true, d.walk >= 0);
        bool notify = recovery_state_step(&monitor, second, true, true, d.walk >= 0);
        // Fixed, connected link and synchronized clock. Start comparisons
        // after the longest warm-up. Tick 1 corresponds to JST midnight.
        if (second >= BREATH_SECONDS) {
            notification_observation_t obs = {
                .walk = s.walk, .breath = s.breath, .motion = s.motion,
                .phase = d.walk < 0 ? OBS_MISSING : ready && notify ? OBS_READY : OBS_RECOVERING,
            };
            notification_plan_observe(&rules, &plan, NOTICE_IDLE, 15 * 3600 + second - 1, second, obs, false);
        }
        printf("%u,%u,%u,%d,%d,%d,%d,%d,%u,%d,%d,%d,%d,%d,%d,%d,%u,%u\n",
               second, accepted, valid_bins, d.walk, d.motion, d.breath, d.breaths_tenths,
               d.recent_walk, d.isolated, d.concentration, d.walk_support, d.motion_support,
               s.walk, s.motion, s.breath, s.breath_blocked, rules.counts.quiet, rules.counts.streak);
    }
}
