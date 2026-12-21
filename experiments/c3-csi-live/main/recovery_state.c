/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "recovery_state.h"

// A second boundary may be seen just before or just after the detector
// publishes that window. Only count the matching window, never its predecessor.
observation_tick_t observation_tick(int64_t now_us, int64_t last_second, bool connected,
                                    int64_t completed_second)
{
    int64_t second = now_us / 1000000;
    if (second == last_second) return OBSERVATION_WAIT;
    if (!connected) return OBSERVATION_MISSING;
    if (completed_second == second) return OBSERVATION_CURRENT;
    // Leave time for the next queue wake even if no frames arrive.
    return now_us % 1000000 < 850000 ? OBSERVATION_WAIT : OBSERVATION_MISSING;
}

void recovery_state_init(recovery_state_t *state)
{
    *state = (recovery_state_t){.last_tick = -1, .missing_since = -1, .phase = RECOVERY_WIFI};
}

void recovery_state_restart(recovery_state_t *state)
{
    int64_t last = state->last_tick;
    recovery_state_init(state);
    state->last_tick = last;
}

unsigned recovery_required_seconds(const recovery_state_t *state)
{
    return state->short_loss && !state->qualified ? RECOVERY_RESUME_SECONDS : RECOVERY_STABLE_SECONDS;
}

static bool step(recovery_state_t *state, int64_t seconds, bool connected, bool clock, bool observed,
                 bool local)
{
    if (seconds == state->last_tick) return state->phase == RECOVERY_READY;
    // Missing scheduler ticks cannot establish the duration of a radio outage.
    if (seconds - state->last_tick != 1) recovery_state_restart(state);
    state->last_tick = seconds;
    if (connected && clock && observed) {
        state->missing_since = -1;
        if (state->stable_seconds < RECOVERY_STABLE_SECONDS) ++state->stable_seconds;
        if (state->stable_seconds >= recovery_required_seconds(state)) state->qualified = true;
        if (state->qualified) state->short_loss = false;
        state->phase = state->qualified ? RECOVERY_READY : RECOVERY_CSI;
    } else {
        if (state->missing_since < 0) {
            state->missing_since = seconds;
            // Require a full stable run before allowing another fast recovery.
            state->short_loss = local && state->stable_seconds == RECOVERY_STABLE_SECONDS;
        }
        state->stable_seconds = 0;
        int64_t loss = seconds - state->missing_since + 1;
        if (!connected || !clock || loss >= RECOVERY_LOSS_SECONDS) state->qualified = false;
        if (!connected || !clock || loss >= RECOVERY_LONG_LOSS_SECONDS) state->short_loss = false;
        state->phase = !connected ? RECOVERY_WIFI : !clock ? RECOVERY_CLOCK : RECOVERY_CSI;
    }
    return state->phase == RECOVERY_READY;
}

bool recovery_measurement_step(recovery_state_t *state, int64_t seconds, bool connected, bool observed)
{
    return step(state, seconds, connected, true, observed, true);
}

bool recovery_state_step(recovery_state_t *state, int64_t seconds, bool connected, bool clock, bool observed)
{
    return step(state, seconds, connected, clock, observed, false);
}

const char *recovery_phase_name(recovery_phase_t phase)
{
    static const char *const names[] = {"wifi", "clock", "csi", "ready"};
    return names[phase];
}

void wifi_retry_start(wifi_retry_t *retry, int64_t seconds)
{
    *retry = (wifi_retry_t){.next_attempt = seconds, .scheduled = true};
}

void wifi_retry_failed(wifi_retry_t *retry, int64_t seconds)
{
    // Ignore the disconnect event that follows a timeout we already scheduled.
    if (retry->scheduled) return;
    if (retry->failures < 7) ++retry->failures;
    unsigned delay = retry->failures >= 7 ? 60 : 1U << (retry->failures - 1);
    retry->next_attempt = seconds + delay;
    retry->deadline = 0;
    retry->scheduled = true;
}

void wifi_retry_connected(wifi_retry_t *retry)
{
    *retry = (wifi_retry_t){0};
}

void wifi_retry_lost_ip(wifi_retry_t *retry, int64_t seconds)
{
    retry->scheduled = false;
    retry->deadline = seconds + 30;
}

wifi_retry_action_t wifi_retry_step(wifi_retry_t *retry, int64_t seconds)
{
    if (retry->deadline && seconds >= retry->deadline) {
        retry->deadline = 0;
        wifi_retry_failed(retry, seconds);
        return WIFI_RETRY_DISCONNECT;
    }
    if (retry->scheduled && seconds >= retry->next_attempt) {
        retry->scheduled = false;
        retry->deadline = seconds + 30;
        return WIFI_RETRY_CONNECT;
    }
    return WIFI_RETRY_NONE;
}
