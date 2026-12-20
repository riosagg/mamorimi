/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "measurement_probe.h"
#include "dev_csi.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/inet_chksum.h"
#include "lwip/sockets.h"
#include <unistd.h>
#include <string.h>

enum {
    MIN_GAP_US = 100000, PING_WINDOW_US = 3500000, MIN_PINGS = 10,
    RETRY_DNS_US = 60000000, SLOW_PING_US = 1000000, ECHO_SIZE = 40,
#if CONFIG_CSI_LIVE_DEV_METRICS
    DNS_MAX_DOUBLINGS = 2, // 400 ms for the development timing experiment.
#else
    DNS_MAX_DOUBLINGS = 5, // 3200 ms.
#endif
};

// Use the actual send time, never the previous deadline. A delayed task must
// not catch up by sending several queries together.
int64_t dns_probe_next_send_us(int64_t sent_us, uint32_t replies)
{
    return sent_us + (replies < 2 ? 2 * MIN_GAP_US : MIN_GAP_US);
}

bool dns_probe_allowed(uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns)
{
    uint32_t hosts = ~mask;
    // Both endpoints must be inside the same RFC 1918 block, even if a
    // misconfigured network advertises a very broad subnet.
    bool local = ((gateway >> 24) == 10 && (ip >> 24) == 10) ||
                 ((gateway >> 20) == 0xac1 && (ip >> 20) == 0xac1) ||
                 ((gateway >> 16) == 0xc0a8 && (ip >> 16) == 0xc0a8);
    return local && gateway == dns && ip != gateway &&
           mask && !(hosts & (hosts + 1)) && !((ip ^ gateway) & mask) &&
           (ip & hosts) && (ip & hosts) != hosts &&
           (gateway & hosts) && (gateway & hosts) != hosts;
}

// Wire format only. Never resolve a user name, follow a referral, put an
// answer into the DNS cache, or ask the server for recursion (RD = 0).
static const uint8_t question[] = {9,'l','o','c','a','l','h','o','s','t',0, 0,1, 0,1};
_Static_assert(12 + sizeof(question) == DNS_PROBE_QUERY_SIZE, "DNS question size");

void dns_probe_query(uint8_t packet[DNS_PROBE_QUERY_SIZE], uint16_t id)
{
    memset(packet, 0, 12);
    packet[0] = id >> 8;
    packet[1] = id;
    packet[5] = 1;
    memcpy(packet + 12, question, sizeof(question));
}

bool dns_probe_reply(const uint8_t *packet, size_t size, uint16_t id)
{
    // A negative reply also produces a radio frame. Do not use its contents.
    return size >= DNS_PROBE_QUERY_SIZE && packet[0] == (id >> 8) &&
           packet[1] == (uint8_t)id && (packet[2] & 0xf8) == 0x80 &&
           packet[4] == 0 && packet[5] == 1 &&
           !memcmp(packet + 12, question, sizeof(question));
}

// A reply arriving after the next send is still useful. Retain the last
// eight IDs, including already matched ones, so duplicates cannot count.
uint16_t dns_probe_track(dns_probe_window_t *w, uint16_t id)
{
    unsigned count = w->sent < DNS_PROBE_WINDOW ? w->sent : DNS_PROBE_WINDOW;
    for (unsigned i = 0; i < count;) {
        if (id == w->ids[i]) {
            ++id;
            i = 0;
        } else ++i;
    }
    unsigned slot = w->sent++ % DNS_PROBE_WINDOW;
    w->ids[slot] = id;
    w->pending[slot] = true;
    return id;
}

bool dns_probe_match(dns_probe_window_t *w, const uint8_t *packet, size_t size)
{
    for (uint32_t age = 0; age < DNS_PROBE_WINDOW && age < w->sent; ++age) {
        uint32_t seq = w->sent - age;
        unsigned slot = (seq - 1) % DNS_PROBE_WINDOW;
        if (!w->pending[slot] || !dns_probe_reply(packet, size, w->ids[slot])) continue;
        w->pending[slot] = false;
#if CONFIG_CSI_LIVE_DEV_METRICS
        dev_dns_reply(slot);
#endif
        ++w->replies;
        if (seq > w->newest_reply) w->newest_reply = seq;
        return true;
    }
    return false;
}

dns_probe_action_t dns_probe_action(const dns_probe_window_t *w, int64_t since_send_us)
{
    uint32_t unanswered = w->sent - w->newest_reply;
    if (since_send_us < MIN_GAP_US) return DNS_PROBE_WAIT;
    if (!unanswered) return DNS_PROBE_SEND;
    if (unanswered >= DNS_PROBE_WINDOW) {
        // No ninth query. Give in-flight replies a final passive grace period.
        return since_send_us < 1000000 ? DNS_PROBE_WAIT : DNS_PROBE_STOP;
    }
    // Do not spend all eight attempts in a sub-second Wi-Fi outage. Check
    // the socket while backing off, without sending extra traffic.
    if (unanswered > DNS_MAX_DOUBLINGS) unanswered = DNS_MAX_DOUBLINGS;
    int64_t spacing = (int64_t)MIN_GAP_US << unanswered;
    return since_send_us < spacing ? DNS_PROBE_WAIT : DNS_PROBE_SEND;
}

// Both protocols share this task, one connected socket and one send clock.
// An independent periodic ping task could catch up in a burst after a timeout.
static int open_probe(uint32_t ip, uint32_t peer, bool dns)
{
    const struct sockaddr_in local = {.sin_family = AF_INET, .sin_addr.s_addr = ip};
    const struct sockaddr_in target = {.sin_family = AF_INET, .sin_addr.s_addr = peer,
                                       .sin_port = dns ? htons(53) : 0};
    int fd = dns ? socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)
                 : socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    if (fd < 0) return -1;
    int ttl = 1;
    if (setsockopt(fd, IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl)) ||
        bind(fd, (const struct sockaddr *)&local, sizeof(local)) ||
        connect(fd, (const struct sockaddr *)&target, sizeof(target))) {
        close(fd);
        return -1;
    }
    return fd;
}

static void close_probe(measurement_probe_t *p)
{
    if (p->fd >= 0) close(p->fd);
    p->fd = -1;
    p->dns_active = false;
}

static void retry_ping(measurement_probe_t *p, int64_t now)
{
    if (p->dns_active) p->retry_dns_us = now + RETRY_DNS_US;
    close_probe(p);
    p->due_us = now + SLOW_PING_US;
}

// Preserve the original 32-byte Echo payload size. Match a per-session
// cookie and a recent request, not arbitrary ICMP traffic from the peer.
static void make_echo(measurement_probe_t *p, uint8_t packet[ECHO_SIZE])
{
    memset(packet, 0, ECHO_SIZE);
    packet[0] = 8; // ICMP Echo Request
    uint32_t seq = htonl(++p->ping_sent ^ (p->ping_cookie & 0xffff0000u));
    memcpy(packet + 4, &seq, sizeof(seq));
    memcpy(packet + 8, &p->ping_cookie, sizeof(p->ping_cookie));
    uint16_t checksum = inet_chksum(packet, ECHO_SIZE);
    memcpy(packet + 2, &checksum, sizeof(checksum));
}

static bool match_echo(measurement_probe_t *p, uint8_t *packet, size_t size, uint32_t peer)
{
    // A raw IPv4 socket delivers the IP header, including any options.
    if (size < 20 || packet[0] >> 4 != 4 || packet[9] != IPPROTO_ICMP ||
        memcmp(packet + 12, &peer, sizeof(peer))) return false;
    size_t offset = (packet[0] & 15) * 4;
    if (offset < 20 || size != offset + ECHO_SIZE) return false;
    uint8_t *echo = packet + offset;
    if (echo[0] || echo[1] || inet_chksum(echo, ECHO_SIZE) ||
        memcmp(echo + 8, &p->ping_cookie, sizeof(p->ping_cookie))) return false;
    uint32_t seq;
    memcpy(&seq, echo + 4, sizeof(seq));
    seq = ntohl(seq) ^ (p->ping_cookie & 0xffff0000u);
    if (p->ping_sent - seq >= DNS_PROBE_WINDOW ||
        p->ping_sent - seq >= p->ping_sent - p->ping_ack) return false;
    p->ping_ack = seq;
    return true;
}

static void drain_replies(measurement_probe_t *p, uint32_t peer)
{
    uint8_t reply[60 + ECHO_SIZE];
    for (unsigned i = 0; i < DNS_PROBE_WINDOW; ++i) {
        int n = recv(p->fd, reply, sizeof(reply), MSG_DONTWAIT);
        if (n <= 0) break;
        if (p->dns_active) dns_probe_match(&p->window, reply, n);
        else if (match_echo(p, reply, n, peer)) p->ping_since_us = esp_timer_get_time();
    }
}

int64_t measurement_probe_step(measurement_probe_t *p, uint32_t epoch,
                               uint32_t ip, uint32_t peer, bool dns_eligible)
{
    if (p->epoch != epoch || !peer || !ip || (p->dns_active && !dns_eligible)) {
#if CONFIG_CSI_LIVE_DEV_METRICS
        if (p->dns_active) dev_dns_close(false);
#endif
        close_probe(p);
        // A new lease invalidates every pending reply. Retain only the pacing
        // guard so even a very fast reassociation cannot double the send rate.
        int64_t last = p->last_send_us;
        *p = (measurement_probe_t){.epoch = epoch, .fd = -1, .last_send_us = last,
                                   .due_us = last + MIN_GAP_US};
    }
    if (!peer || !ip) return 0;
    if (esp_timer_get_time() < p->due_us) return p->due_us;
    if (p->fd < 0) {
        p->fd = open_probe(ip, peer, false);
        if (p->fd < 0) {
            retry_ping(p, esp_timer_get_time());
            return p->due_us;
        }
        esp_fill_random(&p->ping_cookie, sizeof(p->ping_cookie));
        p->ping_sent = p->ping_ack = 0;
        p->ping_since_us = esp_timer_get_time();
    }
    drain_replies(p, peer);
    int64_t now = esp_timer_get_time();
    bool ping_missing = !p->dns_active && p->ping_sent - p->ping_ack >= MIN_PINGS &&
                        now - p->ping_since_us >= PING_WINDOW_US;
    if (ping_missing && dns_eligible && now >= p->retry_dns_us) {
        close_probe(p);
        p->fd = open_probe(ip, peer, true);
        if (p->fd < 0) {
            p->retry_dns_us = now + RETRY_DNS_US;
            retry_ping(p, now);
            return p->due_us;
        }
        p->window = (dns_probe_window_t){0};
        p->dns_active = true;
    }

    uint8_t packet[ECHO_SIZE];
    size_t size = ECHO_SIZE;
    if (p->dns_active) {
        dns_probe_action_t action = dns_probe_action(&p->window, now - p->last_send_us);
        if (action == DNS_PROBE_STOP) {
#if CONFIG_CSI_LIVE_DEV_METRICS
            dev_dns_close(true);
#endif
            retry_ping(p, now);
            return p->due_us;
        }
        if (action == DNS_PROBE_WAIT) {
#if CONFIG_CSI_LIVE_DEV_METRICS
            if (p->window.newest_reply != p->window.sent) dev_dns_backoff();
#endif
            p->due_us = now + MIN_GAP_US;
            return p->due_us;
        }
        uint16_t id;
        esp_fill_random(&id, sizeof(id));
        dns_probe_query(packet, dns_probe_track(&p->window, id));
        size = DNS_PROBE_QUERY_SIZE;
    } else {
        make_echo(p, packet);
    }
    int sent = send(p->fd, packet, size, MSG_DONTWAIT);
    p->last_send_us = esp_timer_get_time();
#if CONFIG_CSI_LIVE_DEV_METRICS
    if (p->dns_active) {
        if (sent == (int)size)
            dev_dns_sent((p->window.sent - 1) % DNS_PROBE_WINDOW, p->last_send_us);
        else {
            dev_dns_send_error();
            dev_dns_close(false);
        }
    }
#endif
    if (sent != (int)size) retry_ping(p, p->last_send_us);
    else if (p->dns_active)
        p->due_us = dns_probe_next_send_us(p->last_send_us, p->window.replies);
    else
        p->due_us = p->last_send_us + (ping_missing ? SLOW_PING_US : MIN_GAP_US);
    return p->due_us;
}
