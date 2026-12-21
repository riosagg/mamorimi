/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Per-client and global login throttling.
//
// The dashboard has one password shared by the household. A failed attempt must
// not lock every other device out, so waits are tracked per TCP peer address.
// The caller supplies the address from the accepted socket; HTTP headers are
// never used because they can be forged.
//
// A small global counter still bounds the total PBKDF2 work: once many failures
// are observed in a row, every client waits a short, fixed interval. This keeps
// the ESP32 responding without turning a single bad client into a household-wide
// outage. All state lives in RAM and is deliberately lost on restart.

enum {
    LOGIN_CLIENT_SLOTS = 4,           // Tracked peer addresses.
    LOGIN_MAX_FAILURES = 6,           // Per-client backoff cap (60 seconds).
    LOGIN_CLIENT_IDLE_USEC = 15 * 60 * 1000000LL, // Forget an inactive peer.
    LOGIN_GLOBAL_FAILURES = 8,        // Burst threshold before the global brake.
    LOGIN_GLOBAL_DELAY_USEC = 2 * 1000000LL, // 2 seconds, far below the per-client wait.
    LOGIN_GLOBAL_RESET_USEC = 10 * 60 * 1000000LL, // A quiet period ends the burst.
};

typedef struct {
    uint32_t address; // Peer IPv4 in network byte order; 0 for unknown peers.
    unsigned failures;
    int64_t retry_at; // Monotonic microseconds.
    int64_t last_seen;
    bool used;
} login_client_t;

typedef struct {
    login_client_t clients[LOGIN_CLIENT_SLOTS];
    unsigned global_failures;
    int64_t global_retry_at;
    int64_t last_failure;
    unsigned evictions;
} login_limits_t;

void login_limits_init(login_limits_t *limits);

// Seconds the peer must wait before another attempt, 0 when allowed now.
unsigned login_limits_delay(const login_limits_t *limits, uint32_t address, int64_t now_usec);

// Record a failed password verification from this peer.
void login_limits_failed(login_limits_t *limits, uint32_t address, int64_t now_usec);

// Record a successful sign-in: this peer is forgotten and the global brake resets.
void login_limits_succeeded(login_limits_t *limits, uint32_t address);
