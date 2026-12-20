/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "telegram_remote.h"
#include "telegram_settings.h"
#include "debug_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_timer.h"

typedef struct {
    debug_export_t view;
    debug_telegram_request_t request;
    int64_t first, boot_utc;
    unsigned events[3];
    size_t bytes;
    char chunk[896], caption[256], filename[48];
} log_upload_t;

// Measure Content-Length and count events, then emit exactly the same snapshot.
// Only the current chunk is in RAM. No network write holds the recording lock.
static bool stream_csv(void *context, telegram_write_fn write, void *sink)
{
    log_upload_t *job = context;
    debug_minute_t row;
    size_t used = 0;
    // The expanded header need not share a buffer with the first row.
    if (!write) job->bytes = strlen(debug_csv_header);
    else if (telegram_poll_interrupted() || !device_debug_read(&job->view, job->first, &row, &job->request) ||
             !write(sink, debug_csv_header, strlen(debug_csv_header))) return false;
    for (int64_t i = job->first; i <= job->view.last_minute; ++i) {
        if (telegram_poll_interrupted() || !device_debug_read(&job->view, i, &row, &job->request))
            return false;
        int n = debug_csv_row(&job->view, i, &row, job->boot_utc, job->chunk + used, sizeof(job->chunk) - used);
        if (n < 0) return false;
        used += n;
        if (!write) {
            job->events[0] += row.walk_events;
            job->events[1] += row.motion_events;
            job->events[2] += row.breath_events;
        }
        if (sizeof(job->chunk) - used < DEBUG_CSV_LINE || i == job->view.last_minute) {
            if (!write) job->bytes += used;
            else if (!write(sink, job->chunk, used)) return false;
            used = 0;
        }
    }
    // Recheck the session before closing the multipart body after a slow write.
    return device_debug_read(&job->view, job->view.last_minute, &row, &job->request);
}

static bool describe_log(log_upload_t *job, telegram_language_t language)
{
    char start[24], end[24];
    struct tm tm;
    time_t first = job->boot_utc + job->view.start + job->first * 60 + 9 * 3600;
    time_t last = job->boot_utc + job->view.end;
    if (!gmtime_r(&last, &tm) ||
        !strftime(job->filename, sizeof(job->filename), "mamorimi-%Y-%m-%dT%H-%M-%SZ.csv", &tm)) return false;
    last += 9 * 3600;
    if (!gmtime_r(&first, &tm) || !strftime(start, sizeof(start), "%Y-%m-%d %H:%M:%S", &tm) ||
        !gmtime_r(&last, &tm) || !strftime(end, sizeof(end), "%Y-%m-%d %H:%M:%S", &tm)) return false;
    int n = snprintf(job->caption, sizeof(job->caption), telegram_text(language, TG_TEXT_LOG_CAPTION),
                     start, end, job->events[0], job->events[1], job->events[2]);
    return n > 0 && n < (int)sizeof(job->caption);
}

uint64_t telegram_log_grant(const telegram_destination_t *destination)
{
    uint32_t revision = telegram_clock_ready() ? telegram_private_revision(destination) : 0;
    return revision ? device_debug_grant(revision) : 0;
}

const char *telegram_send_log(const telegram_destination_t *destination, telegram_language_t language,
                              unsigned hours, int64_t requested, uint64_t grant)
{
    uint32_t revision = telegram_private_revision(destination);
    if (!revision || !telegram_clock_ready() || !hours || hours > 12 || telegram_poll_interrupted())
        return NULL;
    log_upload_t *job = calloc(1, sizeof(*job));
    if (!job) return telegram_send_text(destination, telegram_text(language, TG_TEXT_LOG_FAILED));
    job->request = (debug_telegram_request_t){.revision = revision, .requested = requested, .grant = grant};
    if (!device_debug_snapshot(&job->view, &job->request)) {
        free(job);
        return telegram_send_text(destination, telegram_text(language, TG_TEXT_LOG_DISABLED));
    }
    job->boot_utc = (int64_t)time(NULL) - esp_timer_get_time() / 1000000;
    job->first = job->view.last_minute + 1 - 60 * (int64_t)hours;
    if (job->first < job->view.first_minute) job->first = job->view.first_minute;
    const char *error = "unavailable";
    if (stream_csv(job, NULL, NULL) && describe_log(job, language)) {
        telegram_document_t file = {
            .filename = job->filename, .caption = job->caption, .size = job->bytes,
            .context = job, .stream = stream_csv,
        };
        error = telegram_send_document(destination, &file);
    }
    free(job);
    // Never automatically re-send a file, even if the final acknowledgement was lost.
    if (!error || !strcmp(error, "rate") || !strcmp(error, "token")) return error;
    if (telegram_poll_interrupted() || telegram_private_revision(destination) != revision) return NULL;
    return telegram_send_text(destination, telegram_text(language, TG_TEXT_LOG_FAILED));
}
