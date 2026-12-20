/* SPDX-License-Identifier: AGPL-3.0-only */
#include "measurement_probe.h"
#include "dev_csi.h"
#include "measurement.h"
#include "lwip/sockets.h"
#include "lwip/inet_chksum.h"
#include "esp_timer.h"
#include "esp_random.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_dns(void)
{
    assert(dns_probe_next_send_us(0, 0) == 200000);
    assert(dns_probe_next_send_us(200000, 1) == 400000);
    assert(dns_probe_next_send_us(400000, 2) == 500000);
    // A late wake-up does not create a burst, even past the 32-bit boundary.
    int64_t late = INT64_C(5000000000);
    for (int i=0; i<10; ++i) late = dns_probe_next_send_us(late, 10);
    assert(late == INT64_C(5001000000));
    uint32_t gw = 0xc0a80101, ip = gw + 1, mask = 0xffffff00;
    assert(dns_probe_allowed(ip, mask, gw, gw));
    assert(dns_probe_allowed(0x0a010203, mask, 0x0a010201, 0x0a010201));
    assert(dns_probe_allowed(0xac1f0102, mask, 0xac1f0101, 0xac1f0101));
    assert(!dns_probe_allowed(ip, mask, gw, 0x08080808));
    assert(!dns_probe_allowed(ip, mask, gw, gw + 9)); // A separate LAN resolver.
    assert(!dns_probe_allowed(ip, mask, ip, ip));
    assert(!dns_probe_allowed(0xac200102, mask, 0xac200101, 0xac200101));
    assert(!dns_probe_allowed(0x0b010203, 0xf0000000, 0x0a010201, 0x0a010201));
    assert(!dns_probe_allowed(ip, mask, gw + 256, gw + 256));
    assert(!dns_probe_allowed(ip, mask, gw - 1, gw - 1));
    assert(!dns_probe_allowed(ip, mask, gw + 254, gw + 254));
    assert(!dns_probe_allowed(ip, 0, gw, gw));
    assert(!dns_probe_allowed(ip, 0xff00ff00, gw, gw));
    assert(!dns_probe_allowed(0x08080809, mask, 0x08080808, 0x08080808));
    uint8_t query[DNS_PROBE_QUERY_SIZE];
    dns_probe_query(query, 0x12ab);
    const uint8_t expected[] = {0x12,0xab,0,0,0,1,0,0,0,0,0,0,
        9,'l','o','c','a','l','h','o','s','t',0,0,1,0,1};
    assert(sizeof(query) == sizeof(expected) && !memcmp(query, expected, sizeof(query)));
    assert(!dns_probe_reply(query, sizeof(query), 0x12ab));
    query[2] = 0x80;
    assert(dns_probe_reply(query, sizeof(query), 0x12ab));
    for (size_t i = 0; i < sizeof(query); ++i) assert(!dns_probe_reply(query, i, 0x12ab));
    assert(!dns_probe_reply(query, sizeof(query), 0x12ac));
    query[3] = 5; // REFUSED is still a response. No DNS answer is used.
    assert(dns_probe_reply(query, sizeof(query), 0x12ab));
    query[13] ^= 1;
    assert(!dns_probe_reply(query, sizeof(query), 0x12ab));

    dns_probe_window_t w = {0};
#if CONFIG_CSI_LIVE_DEV_METRICS
    const int64_t backoff[] = {100000,200000,400000,400000,400000,400000,400000,400000};
#else
    const int64_t backoff[] = {100000,200000,400000,800000,1600000,3200000,3200000,3200000};
#endif
    for (int i = 0; i < 8; ++i) {
        assert(dns_probe_action(&w, backoff[i]-1) == DNS_PROBE_WAIT);
        assert(dns_probe_action(&w, backoff[i]) == DNS_PROBE_SEND);
        // Even colliding random IDs have to remain distinct in the window.
        assert(dns_probe_track(&w, 0xfffe) == (uint16_t)(0xfffe + i));
    }
    assert(dns_probe_action(&w, 100000) == DNS_PROBE_WAIT);
    assert(dns_probe_action(&w, 999999) == DNS_PROBE_WAIT);
    assert(dns_probe_action(&w, 1000000) == DNS_PROBE_STOP);
    assert(w.sent == 8 && !w.replies);
    dns_probe_query(query, 0xffff);
    query[2] = 0x80;
    assert(dns_probe_match(&w, query, sizeof(query))); // Second reply after the eighth send.
    assert(!dns_probe_match(&w, query, sizeof(query))); // Duplicate.
    assert(w.newest_reply == 2 && w.replies == 1);
    assert(dns_probe_action(&w, backoff[6] - 1) == DNS_PROBE_WAIT);
    assert(dns_probe_action(&w, backoff[6]) == DNS_PROBE_SEND);
    dns_probe_track(&w, 0x10);
    dns_probe_query(query, 0xfffe);
    query[2] = 0x80;
    assert(!dns_probe_match(&w, query, sizeof(query))); // Outside the window.
    dns_probe_query(query, 0x10);
    query[2] = 0x80;
    assert(dns_probe_match(&w, query, sizeof(query)));
    assert(dns_probe_action(&w, 100000) == DNS_PROBE_SEND);
    dns_probe_query(query, 1);
    query[2] = 0x80;
    assert(dns_probe_match(&w, query, sizeof(query))); // Reordering cannot rewind the latest ID.
    assert(w.newest_reply == 9 && w.replies == 3);
    // A reply to the latest query after a two-second gap restores normal pacing.
    w = (dns_probe_window_t){0};
    int64_t sent_at = -100000;
    for (int64_t us=0; us<2000000; us+=100000) {
        dns_probe_action_t action = dns_probe_action(&w, us - sent_at);
        assert(action != DNS_PROBE_STOP);
        if (action == DNS_PROBE_SEND) {
            dns_probe_track(&w, 42);
            sent_at = us;
        }
    }
#if CONFIG_CSI_LIVE_DEV_METRICS
    assert(w.sent == 6);
#else
    assert(w.sent == 4);
#endif
    dns_probe_query(query, w.ids[w.sent - 1]);
    query[2] = 0x80;
    assert(dns_probe_match(&w, query, sizeof(query)));
    assert(dns_probe_action(&w, 2000000 - sent_at) == DNS_PROBE_SEND);
}

// A simulated router and clock drive the production state machine, including
// the actual requests, switching, loss handling and socket lifetime.
static int64_t now = 1000000, last_send;
static uint32_t ip, gateway;
static bool opened, dns, answer_ping, answer_dns, fail_dns, bad_echo;
static bool fail_send;
static unsigned pings, queries;
static int64_t previous_query, last_close_dns;
static bool probe_query_pending;
static uint8_t reply[100];
static size_t queued;

int64_t esp_timer_get_time(void) { return now; }
void esp_fill_random(void *out, size_t n) { memset(out, 0x5a, n); }

uint16_t inet_chksum(const void *data, uint16_t length)
{
    const uint8_t *bytes = data;
    uint32_t sum = 0;
    assert(length % 2 == 0);
    for (unsigned i = 0; i < length; i += 2) sum += (bytes[i] << 8) | bytes[i+1];
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return htons((uint16_t)~sum);
}

int probe_socket(int domain, int type, int protocol)
{
    assert(!opened && domain == AF_INET);
    dns = type == SOCK_DGRAM;
    assert(dns ? protocol == IPPROTO_UDP : (type == SOCK_RAW && protocol == IPPROTO_ICMP));
    if (dns && fail_dns) return -1;
    opened = true;
    return 7;
}

int probe_setsockopt(int fd, int level, int option, const void *value, socklen_t size)
{
    assert(fd == 7 && level == IPPROTO_IP && option == IP_TTL);
    assert(size == sizeof(int) && *(const int *)value == 1);
    return 0;
}

int probe_bind(int fd, const struct sockaddr *address, socklen_t size)
{
    const struct sockaddr_in *a = (const struct sockaddr_in *)address;
    assert(fd == 7 && size == sizeof(*a) && a->sin_family == AF_INET && a->sin_addr.s_addr == ip);
    return 0;
}

int probe_connect(int fd, const struct sockaddr *address, socklen_t size)
{
    const struct sockaddr_in *a = (const struct sockaddr_in *)address;
    assert(fd == 7 && size == sizeof(*a) && a->sin_family == AF_INET);
    assert(a->sin_addr.s_addr == gateway && ntohs(a->sin_port) == (dns ? 53 : 0));
    return 0;
}

ssize_t probe_send(int fd, const void *buffer, size_t size, int flags)
{
    assert(opened && fd == 7 && !queued && flags == MSG_DONTWAIT);
    assert(now - last_send >= 100000); // Combined cap, even on switches and reconnects.
    last_send = now;
    const uint8_t *bytes = buffer;
    if (dns) {
        if (last_close_dns) {
            assert(now - last_close_dns >= 60000000);
            last_close_dns = 0;
        }
        if (!answer_dns && probe_query_pending) assert(now - previous_query >= 200000);
        previous_query = now;
        probe_query_pending = !answer_dns;
        ++queries;
        assert(size == DNS_PROBE_QUERY_SIZE && bytes[2] == 0 && bytes[3] == 0);
        if (fail_send) return -1;
        if (answer_dns) {
            memcpy(reply, bytes, size);
            reply[2] = 0x80;
            queued = size;
        }
    } else {
        ++pings;
        assert(size == 40 && bytes[0] == 8 && !bytes[1] && !inet_chksum(bytes, size));
        if (answer_ping) {
            memset(reply, 0, 20);
            reply[0] = 0x45;
            reply[9] = IPPROTO_ICMP;
            memcpy(reply + 12, &gateway, sizeof(gateway));
            memcpy(reply + 20, bytes, size);
            reply[20] = reply[22] = reply[23] = 0;
            if (bad_echo) reply[28] ^= 1;
            uint16_t checksum = inet_chksum(reply + 20, size);
            memcpy(reply + 22, &checksum, sizeof(checksum));
            queued = size + 20;
        }
    }
    // Model time spent in the send call. Never schedule relative to an old deadline.
    now += 70;
    return size;
}

ssize_t probe_recv(int fd, void *buffer, size_t size, int flags)
{
    assert(opened && fd == 7 && flags == MSG_DONTWAIT);
    if (!queued) return -1;
    assert(size >= queued);
    memcpy(buffer, reply, queued);
    ssize_t n = queued;
    queued = 0;
    return n;
}

int probe_close(int fd)
{
    assert(opened && fd == 7);
    if (dns && !answer_dns) last_close_dns = now;
    probe_query_pending = false;
    opened = false;
    queued = 0;
    return 0;
}

static measurement_probe_t probe = {.fd = -1};
static uint32_t epoch = 1;
static void advance(int64_t duration, bool eligible)
{
    int64_t end = now + duration;
    while (now < end) {
        int64_t due = measurement_probe_step(&probe, epoch, ip, gateway, eligible);
        assert(due > now);
        now = due < end ? due : end;
    }
}

// Drive both production state machines with a dummy router. For each matched
// reply supply one synthetic CSI frame. A receive timeout advances the detector
// even during DNS backoff, when the next probe can be several seconds away.
static void test_dns_recovery(void)
{
    measurement_t meter;
    measurement_init(&meter);
    measurement_frame_t frame = {.epoch = ++epoch,
        .profile = {.length = 125, .channel = 1, .mode = 1, .rate = 7}};
    memset(frame.lltf, 4, sizeof(frame.lltf));
    int64_t start = now, last_second = -1;
    bool running = false, paused = false, fallback = false, resumed = false;
    answer_ping = fail_dns = false;
    while (now - start < 180000000) {
        int64_t elapsed = now - start;
        answer_dns = elapsed < 50000000 || elapsed >= 70000000;
        uint32_t previous = probe.window.replies;
        int64_t due = measurement_probe_step(&probe, epoch, ip, gateway, true);
        assert(due > now);
        measurement_link_t link = {.epoch = epoch, .connected = true, .dns_active = probe.dns_active,
            .dns_sent = probe.window.sent, .dns_replies = probe.window.replies};
        bool received = link.dns_active && link.dns_replies > previous;
        frame.bin = now / MEASUREMENT_BIN_US;
        measurement_snapshot_t sample;
        if (measurement_step(&meter, now, link, received ? &frame : NULL, &sample) == MEASUREMENT_SECOND) {
            assert(sample.second > last_second);
            last_second = sample.second;
            if (elapsed >= 45000000 && elapsed < 50000000) {
                assert(sample.ready && link.dns_active && sample.counts.accepted >= 9);
                running = true;
            } else if (elapsed >= 52000000 && elapsed < 115000000) {
                assert(!sample.ready && !sample.valid);
                paused = true;
                if (!link.dns_active) fallback = true;
            } else if (elapsed >= 170000000) {
                assert(sample.ready && link.dns_active && sample.counts.accepted >= 9);
                resumed = true;
            }
        }
        now = due < now + 40000 ? due : now + 40000;
    }
    assert(running && paused && fallback && resumed);
    assert(!measurement_probe_step(&probe, ++epoch, 0, 0, false) && !opened);
    puts("DNS recovery passed: active sampling, router outage, bounded retries and automatic measurement restart.");
}

#if CONFIG_CSI_LIVE_DEV_METRICS
static void test_dns_diagnostics(void)
{
    dev_csi_snapshot_t start, s;
    dev_csi_snapshot(&start);
    const dev_totals_t *a = &start.totals;
    assert(a->sent == queries && a->replies > 860000 && a->backoffs && !a->send_errors);
    assert(a->expired >= 8 && a->abandoned && !start.pending);
    assert(a->sent == a->replies + a->expired + a->abandoned);
    assert(start.latency_count == a->replies && start.latency_max_us >= 200000);
    // A reserved ID does not count as a send if the actual socket write fails.
    fail_send = answer_dns = true;
    answer_ping = false;
    advance(5000000, true);
    fail_send = false;
    assert(!measurement_probe_step(&probe, ++epoch, 0, 0, false));
    dev_csi_snapshot(&s);
    assert(s.totals.send_errors == 1 && s.totals.sent == a->sent && !s.pending);
    assert(!s.latency_count && !s.latency_sum_us && !s.latency_max_us);

    // Delayed, reordered replies with colliding random IDs. Span a snapshot
    // and use the original send time even above the 32-bit timer boundary.
    dns_probe_window_t w = {0};
    uint8_t packet[DNS_PROBE_QUERY_SIZE];
    uint16_t ids[3];
    for (unsigned i = 0; i < 3; ++i) {
        ids[i] = dns_probe_track(&w, 65535);
        dev_dns_sent(i, now);
        now += 100000;
    }
    dev_csi_snapshot(&s);
    assert(s.pending == 3 && s.oldest_us == 300000 && !s.latency_count);
    for (int i = 2; i >= 1; --i) {
        dns_probe_query(packet, ids[i]);
        packet[2] = 0x80;
        assert(dns_probe_match(&w, packet, sizeof(packet)));
        assert(!dns_probe_match(&w, packet, sizeof(packet)));
    }
    dev_csi_snapshot(&s);
    assert(s.pending == 1 && s.latency_count == 2 && s.latency_sum_us == 300000);
    assert(s.latency_max_us == 200000 && s.totals.replies == a->replies + 2);
    now += 1000000;
    dns_probe_query(packet, ids[0]);
    packet[2] = 0x80;
    assert(dns_probe_match(&w, packet, sizeof(packet)));
    dev_csi_snapshot(&s);
    assert(!s.pending && s.latency_count == 1 && s.latency_max_us == 1300000);
    for (unsigned i = 0; i <= DNS_PROBE_WINDOW; ++i) dev_dns_sent(i % DNS_PROBE_WINDOW, ++now);
    dev_csi_snapshot(&s);
    assert(s.pending == DNS_PROBE_WINDOW && s.totals.expired == a->expired + 1);
    dev_dns_close(false);
    dev_csi_snapshot(&s);
    assert(!s.pending && s.totals.abandoned == a->abandoned + DNS_PROBE_WINDOW);
    assert(s.totals.sent == s.totals.replies + s.totals.expired + s.totals.abandoned);
    puts("DNS diagnostics passed: 24h, loss, failed send, ID reuse, reordering and delayed replies.");
}
#endif

int main(void)
{
    test_dns();
    assert(!measurement_probe_step(&probe, epoch, 0, 0, false) && !opened);
    ip = htonl(0x0a010203);
    gateway = htonl(0x0a010201);
    answer_ping = answer_dns = true;
    advance(10000000, true);
    assert(pings == 100 && queries == 0 && !probe.dns_active);
    now += 4000000; // A late wake-up with a pending reply must not trigger fallback.
    advance(100000, true);
    assert(pings == 101 && !queries);
    bad_echo = true; // Unrelated ICMP replies must not keep ping mode alive.
    advance(3400000, true);
    assert(!queries);
    advance(600000, true);
    assert(probe.dns_active && queries && probe.window.replies);
    advance(INT64_C(86400000000), true); // No 15-minute lab cutoff.
    assert(probe.dns_active && probe.window.replies > 860000 && queries <= 864010);

    // A very fast lease change discards pending packets and preserves the cap.
    now = probe.due_us;
    advance(1000, true);
    ++epoch;
    ip = htonl(0xc0a82a05);
    gateway = htonl(0xc0a82a01);
    answer_ping = bad_echo = false;
    unsigned before = queries;
    advance(90000000, false); // No local gateway DNS, or a direct Wi-Fi connection.
    assert(!probe.dns_active && !probe.window.sent && queries == before);
    ++epoch;
    answer_dns = false;
    advance(3400000, true);
    assert(queries == before);
    // Eight unanswered queries plus the final wait take 3.6 s in development, 13.6 s otherwise.
    advance(4000000, true);
#if CONFIG_CSI_LIVE_DEV_METRICS
    assert(!probe.dns_active && queries == before + 8);
#else
    assert(probe.dns_active && queries == before + 5);
#endif
    advance(11000000, true);
    assert(!probe.dns_active && queries == before + 8);
    assert(last_close_dns - previous_query >= 1000000);
    // Both schedules wait at least a minute from fallback before retrying DNS.
    advance(last_close_dns + 60000000 - now, true);
    assert(queries == before + 8);
    answer_dns = true;
    advance(6000000, true);
    assert(probe.dns_active && probe.window.replies);
    advance(200000, false);
    assert(!probe.dns_active && !probe.window.sent);
    ++epoch;
    fail_dns = true;
    before = queries;
    advance(6000000, true);
    assert(!probe.dns_active && queries == before && opened && !dns);
    answer_ping = true;
    advance(70000000, true);
    assert(!probe.dns_active && queries == before && probe.ping_ack);
    assert(!measurement_probe_step(&probe, ++epoch, 0, 0, false) && !opened);
    test_dns_recovery();
#if CONFIG_CSI_LIVE_DEV_METRICS
    test_dns_diagnostics();
#endif
    puts("Measurement probes passed: ping, DNS fallback, 24h simulation, loss, reconnect, 10/s cap");
    return 0;
}
