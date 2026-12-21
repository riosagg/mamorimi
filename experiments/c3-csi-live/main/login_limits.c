/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "login_limits.h"

#include <string.h>

static unsigned backoff_seconds(unsigned failures)
{
    if (failures == 0) return 0;
    if (failures > LOGIN_MAX_FAILURES) failures = LOGIN_MAX_FAILURES;
    // 1, 2, 4, 8, 16, 32 and 60 seconds: enough to make guessing pointless while
    // a mistyped password only costs a short wait.
    return failures >= 6 ? 60U : 1U << (failures - 1);
}

static void expire(login_limits_t *limits, int64_t now_usec)
{
    for (unsigned i = 0; i < LOGIN_CLIENT_SLOTS; ++i) {
        login_client_t *client = &limits->clients[i];
        if (!client->used) continue;
        if (now_usec - client->last_seen < LOGIN_CLIENT_IDLE_USEC) continue;
        memset(client, 0, sizeof(*client));
    }
    // The global brake is short-lived; stop applying it once it lapsed and the
    // failures that caused it are older than the idle window.
    if (limits->global_retry_at && now_usec > limits->global_retry_at + LOGIN_CLIENT_IDLE_USEC) {
        limits->global_failures = 0;
        limits->global_retry_at = 0;
    }
}

static login_client_t *find(login_limits_t *limits, uint32_t address)
{
    for (unsigned i = 0; i < LOGIN_CLIENT_SLOTS; ++i) {
        if (limits->clients[i].used && limits->clients[i].address == address) return &limits->clients[i];
    }
    return NULL;
}

static login_client_t *reserve(login_limits_t *limits, uint32_t address, int64_t now_usec)
{
    login_client_t *fallback = &limits->clients[0];
    for (unsigned i = 0; i < LOGIN_CLIENT_SLOTS; ++i) {
        login_client_t *client = &limits->clients[i];
        if (!client->used) {
            fallback = client;
            goto reset;
        }
        // Prefer a slot whose wait has already lapsed so active waits survive
        // table pressure; otherwise replace the least recently seen peer.
        if (client->retry_at <= now_usec) {
            fallback = client;
            goto reset;
        }
        if (client->last_seen < fallback->last_seen) fallback = client;
    }
reset:
    if (fallback->used) ++limits->evictions;
    memset(fallback, 0, sizeof(*fallback));
    fallback->used = true;
    fallback->address = address;
    return fallback;
}

void login_limits_init(login_limits_t *limits)
{
    memset(limits, 0, sizeof(*limits));
}

unsigned login_limits_delay(const login_limits_t *limits, uint32_t address, int64_t now_usec)
{
    int64_t retry_at = 0;
    for (unsigned i = 0; i < LOGIN_CLIENT_SLOTS; ++i) {
        const login_client_t *client = &limits->clients[i];
        if (client->used && client->address == address && client->retry_at > retry_at) retry_at = client->retry_at;
    }
    if (limits->global_retry_at > retry_at) retry_at = limits->global_retry_at;
    if (retry_at <= now_usec) return 0;
    int64_t remaining = retry_at - now_usec;
    unsigned seconds = (unsigned)((remaining + 999999) / 1000000);
    return seconds ? seconds : 1;
}

void login_limits_failed(login_limits_t *limits, uint32_t address, int64_t now_usec)
{
    expire(limits, now_usec);
    login_client_t *client = find(limits, address);
    if (!client) client = reserve(limits, address, now_usec);
    if (client->failures < LOGIN_MAX_FAILURES) ++client->failures;
    client->retry_at = now_usec + (int64_t)backoff_seconds(client->failures) * 1000000;
    client->last_seen = now_usec;
    // The global brake only arms after a burst of failures from several peers; a
    // single mistyped password must not slow down the rest of the household.
    // A quiet period resets the burst counter.
    if (limits->global_failures == 0 || now_usec - limits->last_failure > LOGIN_GLOBAL_RESET_USEC) {
        limits->global_failures = 0;
        limits->global_retry_at = 0;
    }
    limits->last_failure = now_usec;
    if (limits->global_failures < LOGIN_GLOBAL_FAILURES) ++limits->global_failures;
    if (limits->global_failures >= LOGIN_GLOBAL_FAILURES && now_usec >= limits->global_retry_at) {
        limits->global_retry_at = now_usec + LOGIN_GLOBAL_DELAY_USEC;
    }
}

void login_limits_succeeded(login_limits_t *limits, uint32_t address)
{
    login_client_t *client = find(limits, address);
    if (client) memset(client, 0, sizeof(*client));
    limits->global_failures = 0;
    limits->global_retry_at = 0;
    limits->last_failure = 0;
}
