/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Host byte order. Only the private on-link gateway listed as a DNS server.
bool dns_probe_allowed(uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns);
enum { DNS_PROBE_QUERY_SIZE = 27, DNS_PROBE_WINDOW = 8 };
typedef struct {
    uint32_t sent, replies, newest_reply;
    uint16_t ids[DNS_PROBE_WINDOW];
    bool pending[DNS_PROBE_WINDOW];
} dns_probe_window_t;
typedef enum { DNS_PROBE_SEND, DNS_PROBE_WAIT, DNS_PROBE_STOP } dns_probe_action_t;
uint16_t dns_probe_track(dns_probe_window_t *window, uint16_t random_id);
bool dns_probe_match(dns_probe_window_t *window, const uint8_t *packet, size_t size);
dns_probe_action_t dns_probe_action(const dns_probe_window_t *window, int64_t since_send_us);
int64_t dns_probe_next_send_us(int64_t sent_us, uint32_t replies);
void dns_probe_query(uint8_t packet[DNS_PROBE_QUERY_SIZE], uint16_t id);
bool dns_probe_reply(const uint8_t *packet, size_t size, uint16_t id);

// One instance owned by the probe task. Network addresses passed to step()
// are in network byte order, as in esp_netif. Start with .fd = -1.
typedef struct {
    int fd;
    uint32_t epoch;
    int64_t due_us, last_send_us, ping_since_us, retry_dns_us;
    uint32_t ping_cookie, ping_sent, ping_ack;
    bool dns_active;
    dns_probe_window_t window;
} measurement_probe_t;

int64_t measurement_probe_step(measurement_probe_t *probe, uint32_t epoch,
                               uint32_t ip, uint32_t peer, bool dns_eligible);
