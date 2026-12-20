/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "dev_csi.h"
#include "measurement_probe.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include <inttypes.h>
#include <stdio.h>

// One boot lifetime, independent of Wi-Fi, measurement and debug log sessions.
// Only totals and DNS slots cross task boundaries. Never print under the lock.
static portMUX_TYPE diag_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    dev_totals_t totals;
    int64_t sent_us[DNS_PROBE_WINDOW];
    uint64_t latency_count, latency_sum_us, latency_max_us;
    int64_t last_us;
    uint64_t seq;
    dev_csi_event_t events[DEV_EVENT_CAPACITY];
    uint64_t produced, consumed, lost;
    bool selected_once;
} diag;

_Static_assert(sizeof(diag) + sizeof(diag_lock) <= 1536, "Check CSI diagnostics RAM budget");

void dev_csi_count(dev_csi_counter_t counter)
{
    portENTER_CRITICAL(&diag_lock);
    ++diag.totals.csi[counter];
    portEXIT_CRITICAL(&diag_lock);
}

void dev_csi_event(unsigned reason, const csi_selector_t *before, csi_mode_t mode,
                   csi_profile_t after, unsigned old_bins, unsigned new_bins)
{
    if (reason == DEV_INITIAL && diag.selected_once) reason = DEV_REACQUIRED;
    if (after.length) diag.selected_once = true;
    if (diag.produced - diag.consumed == DEV_EVENT_CAPACITY) {
        ++diag.consumed;
        ++diag.lost;
    }
    diag.events[diag.produced++ % DEV_EVENT_CAPACITY] = (dev_csi_event_t){
        .time_us = esp_timer_get_time(), .before = before->selected, .after = after,
        .reason = reason, .old_bins = old_bins, .new_bins = new_bins,
        .old_mode = before->mode, .new_mode = mode,
    };
}

bool dev_csi_next_event(dev_csi_event_t *out, uint64_t *seq)
{
    if (diag.consumed == diag.produced) return false;
    *out = diag.events[diag.consumed % DEV_EVENT_CAPACITY];
    *seq = ++diag.consumed;
    return true;
}

// Use the probe's actual slot, after send succeeds. Matching already checks
// the ID, question and pending flag, including replies arriving out of order.
void dev_dns_sent(unsigned slot, int64_t sent_us)
{
    portENTER_CRITICAL(&diag_lock);
    if (diag.sent_us[slot]) ++diag.totals.expired;
    diag.sent_us[slot] = sent_us;
    ++diag.totals.sent;
    portEXIT_CRITICAL(&diag_lock);
}

void dev_dns_reply(unsigned slot)
{
    portENTER_CRITICAL(&diag_lock);
    if (diag.sent_us[slot]) {
        uint64_t elapsed = esp_timer_get_time() - diag.sent_us[slot];
        diag.sent_us[slot] = 0;
        ++diag.totals.replies;
        ++diag.latency_count;
        diag.latency_sum_us += elapsed;
        if (elapsed > diag.latency_max_us) diag.latency_max_us = elapsed;
    }
    portEXIT_CRITICAL(&diag_lock);
}

void dev_dns_close(bool expired)
{
    portENTER_CRITICAL(&diag_lock);
    for (unsigned i = 0; i < DNS_PROBE_WINDOW; ++i) {
        if (!diag.sent_us[i]) continue;
        if (expired) ++diag.totals.expired;
        else ++diag.totals.abandoned;
        diag.sent_us[i] = 0;
    }
    portEXIT_CRITICAL(&diag_lock);
}

void dev_dns_backoff(void)
{
    portENTER_CRITICAL(&diag_lock);
    ++diag.totals.backoffs;
    portEXIT_CRITICAL(&diag_lock);
}

void dev_dns_send_error(void)
{
    portENTER_CRITICAL(&diag_lock);
    ++diag.totals.send_errors;
    portEXIT_CRITICAL(&diag_lock);
}

void dev_csi_snapshot(dev_csi_snapshot_t *out)
{
    *out = (dev_csi_snapshot_t){.event_seq = diag.produced, .lost = diag.lost, .seq = ++diag.seq};
    portENTER_CRITICAL(&diag_lock);
    out->time_us = esp_timer_get_time();
    out->totals = diag.totals;
    out->elapsed_us = out->time_us - diag.last_us;
    diag.last_us = out->time_us;
    for (unsigned i = 0; i < DNS_PROBE_WINDOW; ++i) {
        if (!diag.sent_us[i]) continue;
        ++out->pending;
        int64_t age = out->time_us - diag.sent_us[i];
        if (age > out->oldest_us) out->oldest_us = age;
    }
    out->latency_count = diag.latency_count;
    out->latency_sum_us = diag.latency_sum_us;
    out->latency_max_us = diag.latency_max_us;
    diag.latency_count = diag.latency_sum_us = diag.latency_max_us = 0;
    portEXIT_CRITICAL(&diag_lock);
}

static const char *reason_name(unsigned reason, char combined[48])
{
    switch (reason) {
    case DEV_INITIAL: return "INITIAL";
    case DEV_REACQUIRED: return "REACQUIRED";
    case DEV_SPARSE: return "SPARSE";
    case DEV_BETTER_COVERAGE: return "BETTER_COVERAGE";
    case DEV_TIMEOUT: return "TIMEOUT";
    default: {
        // A lease change can also stop DNS and invalidate stale history.
        bool wifi = reason & DEV_WIFI_CHANGE, mode = reason & DEV_MODE_CHANGE;
        bool stale = reason & DEV_STALE_HISTORY;
        snprintf(combined, 48, "%s%s%s%s%s", wifi ? "WIFI_CHANGE" : "",
                 wifi && mode ? "|" : "", mode ? "MODE_CHANGE" : "",
                 (wifi || mode) && stale ? "|" : "", stale ? "STALE_HISTORY" : "");
        return combined;
    }
    }
}

static void print_event(uint64_t diagnostic_seq, uint64_t seq, const dev_csi_event_t *e)
{
    csi_profile_t a = e->before, b = e->after;
    char combined[48];
    printf("MAMORIMI_CSI_EVENT {\"diagnosticSeq\":%" PRIu64 ",\"eventSeq\":%" PRIu64
           ",\"eventMs\":%" PRId64 ",\"reason\":\"%s\",\"historyReset\":%u,"
           "\"oldMode\":%u,\"newMode\":%u,\"oldBins\":%u,\"newBins\":%u,"
           "\"before\":[%u,%u,%u,%u,%u,%u],\"after\":[%u,%u,%u,%u,%u,%u]}\n",
           diagnostic_seq, seq, e->time_us / 1000, reason_name(e->reason, combined),
           e->reason != DEV_INITIAL && e->reason != DEV_REACQUIRED,
           e->old_mode, e->new_mode, e->old_bins, e->new_bins,
           a.length, a.channel, a.mode, a.rate, a.stbc, a.antenna,
           b.length, b.channel, b.mode, b.rate, b.stbc, b.antenna);
}

static const char *milliseconds(char buf[24], bool available, uint64_t us)
{
    if (!available) return "null";
    snprintf(buf, 24, "%" PRIu64, us / 1000);
    return buf;
}

void dev_csi_print(int64_t published_us)
{
    dev_csi_snapshot_t s;
    dev_csi_snapshot(&s);
    // Bound console work even after a long stretch with no USB reader.
    for (unsigned i = 0; i < DEV_EVENTS_PER_POLL; ++i) {
        dev_csi_event_t event;
        uint64_t seq;
        if (!dev_csi_next_event(&event, &seq)) break;
        print_event(s.seq, seq, &event);
    }
    const uint64_t *c = s.totals.csi;
    char pub[24], age[24], avg[24], max[24], oldest[24];
    bool published = published_us > 0 && published_us <= s.time_us;
    uint64_t mean = s.latency_count ? s.latency_sum_us / s.latency_count : 0;
    printf("MAMORIMI_CSI_DIAG {\"diagnosticSeq\":%" PRIu64 ",\"diagnosticMs\":%" PRId64
           ",\"diagnosticWindowMs\":%" PRId64 ",\"publishedMs\":%s,\"sampleAgeMs\":%s,"
           "\"csiCallbackTotal\":%" PRIu64 ",\"csiRejectedTotal\":%" PRIu64
           ",\"csiQueueDropTotal\":%" PRIu64 ",\"csiQueuedTotal\":%" PRIu64
           ",\"csiStaleTotal\":%" PRIu64 ",\"csiReceivedTotal\":%" PRIu64
           ",\"csiProfileDropTotal\":%" PRIu64 ",\"csiInvalidTotal\":%" PRIu64
           ",\"csiAcceptedTotal\":%" PRIu64 ",\"eventSeq\":%" PRIu64
           ",\"eventReadSeq\":%" PRIu64 ",\"eventLostTotal\":%" PRIu64
           ",\"dnsSentTotal\":%" PRIu64 ",\"dnsReplyTotal\":%" PRIu64
           ",\"dnsExpiredTotal\":%" PRIu64 ",\"dnsAbandonedTotal\":%" PRIu64
           ",\"dnsBackoffTotal\":%" PRIu64 ",\"dnsSendErrorTotal\":%" PRIu64
           ",\"dnsPending\":%" PRIu64 ",\"dnsOldestPendingMs\":%s"
           ",\"dnsLatencyCount\":%" PRIu64 ",\"dnsLatencyAvgMs\":%s,\"dnsLatencyMaxMs\":%s}\n",
           s.seq, s.time_us / 1000, s.elapsed_us / 1000,
           milliseconds(pub, published, published_us), milliseconds(age, published, s.time_us - published_us),
           c[DEV_CALLBACK], c[DEV_REJECTED], c[DEV_QUEUE_DROP], c[DEV_QUEUED], c[DEV_STALE],
           c[DEV_RECEIVED], c[DEV_PROFILE_DROP], c[DEV_INVALID], c[DEV_ACCEPTED],
           s.event_seq, diag.consumed, s.lost, s.totals.sent, s.totals.replies, s.totals.expired,
           s.totals.abandoned, s.totals.backoffs, s.totals.send_errors, s.pending,
           milliseconds(oldest, s.pending, s.oldest_us), s.latency_count,
           milliseconds(avg, s.latency_count, mean), milliseconds(max, s.latency_count, s.latency_max_us));
    fflush(stdout);
}
