/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if CONFIG_CSI_LIVE_DEV_METRICS
#include "csi_selector.h"

// Never reset by the detector, the link, the DNS window or a log session.
typedef enum {
    DEV_CALLBACK, DEV_REJECTED, DEV_QUEUE_DROP, DEV_QUEUED, DEV_STALE,
    DEV_RECEIVED, DEV_PROFILE_DROP, DEV_INVALID, DEV_ACCEPTED, DEV_CSI_COUNT
} dev_csi_counter_t;

typedef enum {
    DEV_INITIAL = 1, DEV_REACQUIRED = 2, DEV_SPARSE = 4, DEV_BETTER_COVERAGE = 8,
    DEV_TIMEOUT = 16, DEV_WIFI_CHANGE = 32, DEV_MODE_CHANGE = 64, DEV_STALE_HISTORY = 128
} dev_csi_reason_t;

enum { DEV_EVENT_CAPACITY = 16, DEV_EVENTS_PER_POLL = 2 };

typedef struct {
    int64_t time_us;
    csi_profile_t before, after;
    uint8_t reason, old_bins, new_bins, old_mode, new_mode;
} dev_csi_event_t;

typedef struct {
    uint64_t csi[DEV_CSI_COUNT];
    uint64_t sent, replies, expired, abandoned, backoffs, send_errors;
} dev_totals_t;

typedef struct {
    dev_totals_t totals;
    int64_t time_us, elapsed_us, oldest_us;
    uint64_t seq, event_seq, lost, pending, latency_count, latency_sum_us, latency_max_us;
} dev_csi_snapshot_t;

void dev_csi_count(dev_csi_counter_t counter);
// The capture task owns both selection and the USB event reader.
void dev_csi_event(unsigned reason, const csi_selector_t *before, csi_mode_t mode,
                   csi_profile_t after, unsigned old_bins, unsigned new_bins);
bool dev_csi_next_event(dev_csi_event_t *out, uint64_t *seq);
void dev_dns_sent(unsigned slot, int64_t sent_us);
void dev_dns_reply(unsigned slot);
void dev_dns_close(bool expired);
void dev_dns_backoff(void);
void dev_dns_send_error(void);
// Only interval latency statistics restart when a diagnostic snapshot is taken.
void dev_csi_snapshot(dev_csi_snapshot_t *out);
void dev_csi_print(int64_t published_us);
#else
#define dev_csi_count(counter) ((void)0)
#endif
