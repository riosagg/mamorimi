/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { CSI_GROUP_LIMIT = 8 };
typedef enum { CSI_HOME_PING, CSI_HOME_DNS, CSI_DIRECT_PING } csi_mode_t;

// Only 20 MHz frames from one peer and one connection reach this comparison.
typedef struct {
    uint16_t length;
    uint8_t channel, mode, rate, stbc, antenna;
} csi_profile_t;

bool csi_same_group(csi_profile_t a, csi_profile_t b, csi_mode_t mode);

typedef struct {
    csi_profile_t profile;
    unsigned count;
    uint8_t bins;
} csi_group_t;

typedef struct {
    csi_profile_t selected;
    csi_group_t candidates[CSI_GROUP_LIMIT];
    uint32_t start_bin, last_match;
    uint8_t matched_bins;
    csi_mode_t mode;
    bool thin_window;
} csi_selector_t;

void csi_selector_reset(csi_selector_t *s, uint32_t bin, csi_mode_t mode);
bool csi_selector_accept(csi_selector_t *s, uint32_t bin, csi_profile_t profile);
// Call before feeding the first frame of each new bin. True discards the
// previous detector history because the selected profile changed or expired.
bool csi_selector_advance(csi_selector_t *s, uint32_t bin);
