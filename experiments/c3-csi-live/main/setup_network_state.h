/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "wifi_settings.h"

enum { SETUP_TOKEN_LENGTH = 32, SETUP_CONNECT_SECONDS = 20, SETUP_MAX_SECONDS = 1800, SETUP_HANDOFF_SECONDS = 3 };
typedef enum { SETUP_IDLE, SETUP_CONNECTING, SETUP_READY, SETUP_FAILED, SETUP_CANCELLED, SETUP_EXPIRED } setup_phase_t;
typedef enum { SETUP_REASON_NONE, SETUP_REASON_AUTH, SETUP_REASON_NOT_FOUND, SETUP_REASON_DHCP,
               SETUP_REASON_TIMEOUT, SETUP_REASON_CONNECTION, SETUP_REASON_ADDRESS, SETUP_REASON_DIRECT } setup_reason_t;
typedef struct {
    setup_phase_t phase;
    setup_reason_t reason;
    uint32_t revision, ip;
    int64_t opened, activity, deadline, switch_after;
    bool initial, using_saved, committed, start_pending, stop_pending;
    char cookie[SETUP_TOKEN_LENGTH + 1], csrf[SETUP_TOKEN_LENGTH + 1], operation[SETUP_TOKEN_LENGTH + 1];
    wifi_credentials_t candidate;
} setup_network_state_t;

void setup_state_init(setup_network_state_t *, int64_t now, bool initial, const char *cookie, const char *csrf);
unsigned setup_state_remaining(const setup_network_state_t *, int64_t now);
void setup_state_activity(setup_network_state_t *, int64_t now);
void setup_state_tick(setup_network_state_t *, int64_t now, bool associated);
bool setup_state_session(const setup_network_state_t *, const char *cookies, const char *csrf, bool write, int64_t now);
esp_err_t setup_state_start(setup_network_state_t *, const wifi_credentials_t *, bool saved, const char *id, int64_t now);
void setup_state_ready(setup_network_state_t *, uint32_t revision, uint32_t ip);
void setup_state_failed(setup_network_state_t *, uint32_t revision, setup_reason_t reason);
esp_err_t setup_state_cancel(setup_network_state_t *, const char *id, int64_t now);
bool setup_state_finish(const setup_network_state_t *, const char *id, uint32_t revision, int64_t now);
void setup_state_committed(setup_network_state_t *, int64_t now);
void setup_state_clear(setup_network_state_t *);
const char *setup_phase_name(setup_phase_t);
const char *setup_reason_name(setup_reason_t);
bool setup_ap_address(const uint8_t *address, size_t length);
bool setup_ap_client_address(const uint8_t *address);
bool setup_portal_probe_host(const char *host);
size_t setup_portal_dns_reply(uint8_t *packet, size_t length, size_t capacity);
typedef enum { SETUP_ENCODING_IDENTITY, SETUP_ENCODING_GZIP, SETUP_ENCODING_UNAVAILABLE } setup_encoding_t;
setup_encoding_t setup_select_encoding(char *encodings, bool identity_available, bool gzip_available);
esp_err_t setup_parse_start(const char *body, size_t length, wifi_credentials_t *, bool *saved, bool *direct);
esp_err_t setup_parse_operation(const char *body, size_t length, char id[33], uint32_t *revision, bool finish);
