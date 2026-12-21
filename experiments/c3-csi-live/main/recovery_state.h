/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    RECOVERY_STABLE_SECONDS = 30,
    RECOVERY_LOSS_SECONDS = 5,
    RECOVERY_LONG_LOSS_SECONDS = 10,
    RECOVERY_RESUME_SECONDS = 10,
};
typedef enum { OBSERVATION_WAIT, OBSERVATION_MISSING, OBSERVATION_CURRENT } observation_tick_t;
observation_tick_t observation_tick(int64_t now_us, int64_t last_second, bool connected,
                                    int64_t completed_second);
typedef enum { RECOVERY_WIFI, RECOVERY_CLOCK, RECOVERY_CSI, RECOVERY_READY } recovery_phase_t;
typedef struct {
    int64_t last_tick, missing_since;
    unsigned stable_seconds;
    bool qualified, short_loss;
    recovery_phase_t phase;
} recovery_state_t;

void recovery_state_init(recovery_state_t *state);
// Start a fresh window without accepting the same second twice.
void recovery_state_restart(recovery_state_t *state);
// Only local measurements may use a shorter confirmation after a brief outage.
bool recovery_measurement_step(recovery_state_t *state, int64_t seconds, bool connected, bool observed);
unsigned recovery_required_seconds(const recovery_state_t *state);
bool recovery_state_step(recovery_state_t *state, int64_t seconds, bool connected, bool clock, bool observed);
const char *recovery_phase_name(recovery_phase_t phase);

typedef struct {
    int64_t next_attempt, deadline;
    unsigned failures;
    bool scheduled;
} wifi_retry_t;
typedef enum { WIFI_RETRY_NONE, WIFI_RETRY_CONNECT, WIFI_RETRY_DISCONNECT } wifi_retry_action_t;
void wifi_retry_start(wifi_retry_t *retry, int64_t seconds);
void wifi_retry_failed(wifi_retry_t *retry, int64_t seconds);
void wifi_retry_connected(wifi_retry_t *retry);
void wifi_retry_lost_ip(wifi_retry_t *retry, int64_t seconds);
wifi_retry_action_t wifi_retry_step(wifi_retry_t *retry, int64_t seconds);
