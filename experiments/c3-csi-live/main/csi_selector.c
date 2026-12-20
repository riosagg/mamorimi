/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "csi_selector.h"
#include "dev_csi.h"

#include <string.h>
#include "detector.h"

bool csi_same_group(csi_profile_t a, csi_profile_t b, csi_mode_t mode)
{
    if (!a.length || a.length != b.length || a.channel != b.channel || a.mode != b.mode ||
        a.stbc != b.stbc || a.antenna != b.antenna) return false;
    if (a.rate == b.rate) return true;
    // The direct peer or DNS gateway can adapt its single-stream HT20
    // payload rate without changing the LLTF used by the detector.
    return (mode == CSI_DIRECT_PING || mode == CSI_HOME_DNS) &&
           a.mode == 1 && !a.stbc && a.rate <= 7 && b.rate <= 7;
}

_Static_assert(BINS_PER_SECOND <= 8, "CSI coverage must fit in a byte");

void csi_selector_reset(csi_selector_t *s, uint32_t bin, csi_mode_t mode)
{
    *s = (csi_selector_t){.start_bin = bin, .mode = mode};
}

bool csi_selector_accept(csi_selector_t *s, uint32_t bin, csi_profile_t profile)
{
    uint8_t slot = 1U << (bin % BINS_PER_SECOND);
    if (csi_same_group(s->selected, profile, s->mode)) {
        s->last_match = bin;
        s->matched_bins |= slot;
        return true;
    }
    if (s->selected.length && s->mode == CSI_HOME_PING) return false;
    for (unsigned i = 0; i < CSI_GROUP_LIMIT; ++i) {
        csi_group_t *g = &s->candidates[i];
        if (!g->count || csi_same_group(g->profile, profile, s->mode)) {
            if (!g->count) g->profile = profile;
            ++g->count;
            g->bins |= slot;
            break;
        }
    }
    return false;
}

bool csi_selector_advance(csi_selector_t *s, uint32_t bin)
{
    bool selected = s->selected.length != 0;
    bool check_coverage = s->mode != CSI_HOME_PING;
    if (bin - s->start_bin >= BINS_PER_SECOND && (!selected || check_coverage)) {
        // A dashboard burst can outnumber the probes but cannot fill the
        // detector's 200 ms bins. Compare coverage before raw frame count.
        unsigned current = __builtin_popcount(s->matched_bins);
        unsigned best_coverage = 0;
        csi_group_t best = {0};
        for (unsigned i = 0; i < CSI_GROUP_LIMIT; ++i) {
            csi_group_t g = s->candidates[i];
            if (g.count < BINS_PER_SECOND) continue;
            unsigned coverage = check_coverage ? __builtin_popcount(g.bins) : 0;
            if (check_coverage && coverage < BINS_PER_SECOND - 1) continue;
            if (coverage > best_coverage || (coverage == best_coverage && g.count > best.count)) {
                best = g;
                best_coverage = coverage;
            }
        }
        // Keep a healthy stream on ties. Tolerate a single missed bin
        // before switching, but do not stay locked to a sparse trickle.
        bool prefer = !selected || (best_coverage > current &&
                      (current < BINS_PER_SECOND - 1 || s->thin_window));
        s->thin_window = current < BINS_PER_SECOND;
        s->start_bin = bin;
        s->matched_bins = 0;
        memset(s->candidates, 0, sizeof(s->candidates));
        if (best.count && prefer) {
#if CONFIG_CSI_LIVE_DEV_METRICS
            unsigned reason = !selected ? DEV_INITIAL :
                              current < BINS_PER_SECOND - 1 ? DEV_SPARSE : DEV_BETTER_COVERAGE;
            dev_csi_event(reason, s, s->mode, best.profile, current, __builtin_popcount(best.bins));
#endif
            s->selected = best.profile;
            s->last_match = bin;
            s->thin_window = false;
            return selected;
        }
    }
    if (selected && bin - s->last_match >= 2 * BINS_PER_SECOND) {
#if CONFIG_CSI_LIVE_DEV_METRICS
        dev_csi_event(DEV_TIMEOUT, s, s->mode, (csi_profile_t){0}, __builtin_popcount(s->matched_bins), 0);
#endif
        csi_selector_reset(s, bin, s->mode);
        return true;
    }
    return false;
}
