/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "esp_err.h"
#include "recovery_state.h"

typedef struct {
    const char *phase;
    const char *notice;
    unsigned stable_seconds;
} recovery_status_t;

esp_err_t power_recovery_init(void);
bool power_recovery_tick(int64_t seconds, uint32_t epoch, bool connected, bool clock, bool observed);
void power_recovery_status(recovery_status_t *status);
