/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "telegram_settings.h"

#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/platform_util.h"
#include "audit_log.h"
#include "telegram_api.h"
#include "telegram_remote.h"

enum phase { IDLE, WAITING, FOUND, REVIEW };
enum operation { NONE, BEGIN, LOOKUP, RETRY_TEST, SAVED_TEST, NOTIFICATION, REMOTE, CONFIRM };

typedef struct {
    telegram_destination_t destination;
    enum phase phase;
    char nonce[TG_NONCE_SIZE];
    int64_t deadline_us;
    int64_t offset;
} pairing_t;

// A destination change runs in the existing Telegram worker: the old chat is
// warned first, then the new chat is saved. The HTTP handler therefore returns
// straight away and the request never blocks on Telegram's network latency.
typedef struct {
    telegram_destination_t previous;
    telegram_destination_t next;
} confirm_job_t;

static const char *TAG = "telegram_settings";
static const char record_key[] = "telegram_v1";
static const char language_key[] = "tg_language1";
static atomic_uchar language_setting;
static SemaphoreHandle_t mutex;
static nvs_handle_t settings;
static telegram_destination_t saved;
static pairing_t pairing;
static enum operation operation;
// One handoff to the current poll worker. Only the interrupt check runs
// without the settings lock. All job data and receipts stay under the lock.
static atomic_int after_poll;
static char new_token[TG_TOKEN_SIZE];
static const char *status = "ready";
static uint32_t destination_revision;
static char notification_text[TG_NOTIFICATION_SIZE];
static const char *delivery = "none";
static int64_t next_remote_poll;
static unsigned remote_backoff = 1;
static unsigned remote_stack_minimum = UINT32_MAX;
static atomic_bool clock_synchronized;
static bool clock_start_pending;
static int64_t next_clock_start;
typedef struct {
    uint32_t ticket;
    telegram_receipt_t result;
} receipt_slot_t;
static uint32_t receipt_sequence;
static receipt_slot_t restart_receipt, alert_receipt, *current_receipt;
static confirm_job_t confirm_job;
// Delivery state of the latest destination change, shown by the dashboard.
static const char *change_notice = "none";

static bool valid_token(const char *token)
{
    const char *end = token + strspn(token, "0123456789");
    if (end == token || *end != ':' || strlen(token) >= TG_TOKEN_SIZE || end[1] == '\0') {
        return false;
    }
    return strlen(end + 1) == strspn(end + 1, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
}

bool telegram_clock_ready(void)
{
    return atomic_load(&clock_synchronized) && time(NULL) >= 1704067200;
}

static void time_synced(struct timeval *tv)
{
    (void)tv;
    atomic_store(&clock_synchronized, true);
    ESP_LOGI(TAG, "Telegram clock synchronized");
}

void telegram_settings_init(nvs_handle_t nvs)
{
    if (!mutex) mutex = xSemaphoreCreateMutex();
    if (!mutex) {
        ESP_LOGE(TAG, "Telegram settings unavailable");
        return;
    }
    settings = nvs;
    atomic_store(&clock_synchronized, false);
    saved = (telegram_destination_t){0};
    pairing = (pairing_t){0};
    confirm_job = (confirm_job_t){0};
    operation = NONE;
    atomic_store(&after_poll, NONE);
    delivery = "none";
    status = "ready";
    change_notice = "none";
    next_remote_poll = 0;
    remote_backoff = 1;
    current_receipt = NULL;
    restart_receipt = alert_receipt = (receipt_slot_t){0};
    receipt_sequence = 0;
    size_t size = sizeof(saved);
    if (nvs_get_blob(settings, record_key, &saved, &size) != ESP_OK || size != sizeof(saved)) {
        memset(&saved, 0, sizeof(saved));
    }
    uint8_t language;
    size = sizeof(language);
    if (nvs_get_blob(settings, language_key, &language, &size) != ESP_OK || size != sizeof(language)
        || language >= TG_LANG_COUNT)
        language = TG_LANG_JA;
    atomic_store(&language_setting, language);
    destination_revision = saved.chat[0] ? 1 : 0;
    audit_log_init(settings);
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = time_synced;
    // The first DNS lookup needs an address and DNS servers from DHCP.
    sntp.start = false;
    esp_err_t result = esp_netif_sntp_init(&sntp);
    clock_start_pending = result == ESP_OK;
    next_clock_start = 0;
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "Could not start clock synchronization: %s", esp_err_to_name(result));
    }
}

static void expire_pairing(void)
{
    if (pairing.phase != IDLE && esp_timer_get_time() >= pairing.deadline_us) {
        mbedtls_platform_zeroize(&pairing, sizeof(pairing));
        status = "expired";
    }
}

telegram_language_t telegram_settings_language(void)
{
    return atomic_load(&language_setting);
}

static esp_err_t save_language(const char *code)
{
    telegram_language_t language;
    if (!telegram_language_parse(code, &language)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(mutex, portMAX_DELAY);
    uint8_t previous = telegram_settings_language(), next = language;
    esp_err_t result = ESP_OK;
    if (next != previous) {
        result = nvs_set_blob(settings, language_key, &next, sizeof(next));
        if (result == ESP_OK) {
            result = nvs_commit(settings);
            if (result != ESP_OK && nvs_set_blob(settings, language_key, &previous, sizeof(previous)) == ESP_OK)
                (void)nvs_commit(settings);
        }
        if (result == ESP_OK) atomic_store(&language_setting, next);
    }
    xSemaphoreGive(mutex);
    return result;
}

bool telegram_configured(void)
{
    if (!mutex) {
        return false;
    }
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool configured = saved.chat[0] != '\0';
    xSemaphoreGive(mutex);
    return configured;
}

static void append_audit_json(char *body, size_t capacity)
{
    audit_event_t event;
    int result;
    char old_chat[AUDIT_CHAT_SIZE], new_chat[AUDIT_CHAT_SIZE];
    uint32_t when;
    if (!audit_log_latest(&event, &result, old_chat, new_chat, &when)) return;
    size_t used = strlen(body);
    if (used + 160 >= capacity) return;
    snprintf(body + used, capacity - used,
             ",\"change\":{\"event\":\"%s\",\"result\":\"%s\",\"oldChat\":\"%s\",\"newChat\":\"%s\",\"utc\":%lu,\"count\":%u}",
             audit_event_name(event), result ? "failed" : "ok", old_chat, new_chat,
             (unsigned long)when, audit_log_count());
}

bool telegram_poll_interrupted(void)
{
    return atomic_load(&after_poll) != NONE;
}

static bool worker_available(void)
{
    return operation == NONE || (operation == REMOTE && !telegram_poll_interrupted());
}

void telegram_settings_status(char *body, size_t capacity)
{
    if (!mutex) {
        snprintf(body, capacity, "{\"phase\":\"idle\",\"status\":\"unavailable\"}");
        return;
    }
    static const char *const phases[] = {"idle", "waiting", "found", "review"};
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (operation == NONE) {
        expire_pairing();
    }
    snprintf(body, capacity,
             "{\"configured\":%s,\"savedBot\":\"%s\",\"savedChat\":\"%s\",\"savedKind\":\"%s\","
             "\"phase\":\"%s\",\"bot\":\"%s\",\"nonce\":\"%s\",\"chat\":\"%s\",\"kind\":\"%s\","
             "\"busy\":%s,\"status\":\"%s\",\"changeNotice\":\"%s\",\"language\":\"%s\"",
             saved.chat[0] ? "true" : "false", saved.bot, saved.chat, saved.kind,
             phases[pairing.phase], pairing.destination.bot, pairing.phase == WAITING ? pairing.nonce : "",
             pairing.destination.chat, pairing.destination.kind,
             worker_available() ? "false" : "true",
             status, change_notice, telegram_language_code(telegram_settings_language()));
    append_audit_json(body, capacity);
    size_t used = strlen(body);
    if (used + 2 < capacity) snprintf(body + used, capacity - used, "}");
    xSemaphoreGive(mutex);
}

static void init_pairing(pairing_t *candidate)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t random[16];
    esp_fill_random(random, sizeof(random));
    for (size_t i = 0; i < sizeof(random); ++i) {
        candidate->nonce[i * 2] = hex[random[i] >> 4];
        candidate->nonce[i * 2 + 1] = hex[random[i] & 15];
    }
    candidate->nonce[TG_NONCE_SIZE - 1] = '\0';
    candidate->deadline_us = esp_timer_get_time() + INT64_C(600) * 1000000;
    candidate->phase = WAITING;
}

static const char *run_operation(enum operation job, pairing_t *working)
{
    if (!telegram_clock_ready()) {
        esp_netif_sntp_sync_wait(pdMS_TO_TICKS(6500));
        if (!telegram_clock_ready()) {
            return "clock";
        }
    }
    if (job == BEGIN) {
        const char *error = telegram_verify_bot(&working->destination);
        if (error) {
            return error;
        }
        init_pairing(working);
        ESP_LOGI(TAG, "Telegram Bot verified");
        return "pair";
    }
    if (job == LOOKUP) {
        const char *error = telegram_find_chat(&working->destination, working->nonce, &working->offset);
        if (error) {
            return error;
        }
        working->phase = FOUND;
        mbedtls_platform_zeroize(working->nonce, sizeof(working->nonce));
    }
    if (job != SAVED_TEST && esp_timer_get_time() >= working->deadline_us) {
        return "expired";
    }
    const char *error = telegram_send_test(&working->destination);
    if (error) {
        return error;
    }
    ESP_LOGI(TAG, "Telegram accepted a test notification");
    if (job != SAVED_TEST) {
        working->phase = REVIEW;
    }
    return "sent";
}

// Warn the previous destination that the notice will move. Failure is recorded
// but never blocks the change: the user may be replacing a broken Bot.
static const char *preview_previous_destination(const telegram_destination_t *previous)
{
    return telegram_send_text(previous, telegram_text(telegram_settings_language(), TG_TEXT_PREVIOUS_DESTINATION));
}

static const char *confirm_destination(confirm_job_t *job)
{
    if (!telegram_clock_ready()) {
        esp_netif_sntp_sync_wait(pdMS_TO_TICKS(6500));
        if (!telegram_clock_ready()) {
            return "clock";
        }
    }
    // The new chat already received the test message during "lookup", which is
    // why the pairing is in REVIEW. Only the previous chat is warned here.
    const bool had_previous = job->previous.chat[0] != '\0';
    const char *preview_error = had_previous ? preview_previous_destination(&job->previous) : NULL;
    esp_err_t error = telegram_remote_prepare_pairing(&job->previous, &job->next);
    if (error == ESP_OK) error = nvs_set_blob(settings, record_key, &job->next, sizeof(job->next));
    if (error == ESP_OK) error = nvs_commit(settings);
    telegram_destination_t verified;
    if (error == ESP_OK) {
        size_t size = sizeof(verified);
        error = nvs_get_blob(settings, record_key, &verified, &size);
        if (error == ESP_OK && (size != sizeof(job->next) || memcmp(&verified, &job->next, size))) {
            error = ESP_ERR_INVALID_STATE;
        }
        mbedtls_platform_zeroize(&verified, sizeof(verified));
    }
    if (error != ESP_OK) {
        audit_log_add(AUDIT_CHANGE_SAVE_FAILED, 1, job->previous.chat, job->next.chat,
                      telegram_clock_ready() ? time(NULL) : 0);
        return "storage";
    }
    audit_log_add(had_previous
                      ? (preview_error ? AUDIT_CHANGE_PREVIEW_FAILED : AUDIT_CHANGE_COMPLETED)
                      : AUDIT_CHANGE_FIRST,
                  preview_error ? 1 : 0, job->previous.chat, job->next.chat,
                  telegram_clock_ready() ? time(NULL) : 0);
    ESP_LOGI(TAG, "Telegram destination replaced (previous chat warning %s)",
             preview_error ? "failed" : had_previous ? "delivered" : "not needed");
    return preview_error ? "saved_preview_failed" : "saved";
}

// Called with the settings mutex held, and returns with it held. The network
// request itself always runs without the lock.
static void run_job(enum operation job)
{
    pairing_t working = {0};
    confirm_job_t change = confirm_job;
    if (job == BEGIN) {
        memcpy(working.destination.token, new_token, sizeof(new_token));
        mbedtls_platform_zeroize(new_token, sizeof(new_token));
    } else if (job == SAVED_TEST || job == NOTIFICATION || job == REMOTE) {
        working.destination = saved;
    } else if (job == CONFIRM) {
        mbedtls_platform_zeroize(&confirm_job, sizeof(confirm_job));
    } else {
        working = pairing;
    }
    xSemaphoreGive(mutex);

    const char *result = job == NOTIFICATION
        ? telegram_send_text(&working.destination, notification_text) : job == REMOTE
        ? telegram_remote_poll(&working.destination) : job == CONFIRM
        ? confirm_destination(&change) : run_operation(job, &working);
    // A worker cycle may issue several Telegram requests; the shared HTTP
    // client is dropped here so no socket or TLS state stays between cycles.
    telegram_reuse_end_cycle();

    bool destination_saved = job == CONFIRM && (!strcmp(result, "saved") || !strcmp(result, "saved_preview_failed"));
    if (destination_saved) telegram_remote_destination_changed();
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (job == NOTIFICATION) {
        delivery = result ? result : "accepted";
        if (current_receipt) {
            int64_t finished_us = esp_timer_get_time();
            unsigned delay = telegram_retry_after();
            if (current_receipt == &alert_receipt && result && !strcmp(result, "rate")) {
                // Round up to a whole sampling tick so we never retry early.
                finished_us += 999999;
                if (delay < 30) delay = 30;
            }
            current_receipt->result = (telegram_receipt_t){
                .state = result ? TG_RECEIPT_FAILED : TG_RECEIPT_ACCEPTED,
                .error = result, .retry_at = finished_us / 1000000 + delay,
                .accepted_utc = result ? 0 : time(NULL),
            };
            current_receipt = NULL;
        }
        mbedtls_platform_zeroize(notification_text, sizeof(notification_text));
        ESP_LOGI(TAG, "Telegram automatic notification: %s", delivery);
    } else if (job == REMOTE) {
        unsigned free_stack = uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
        if (free_stack < remote_stack_minimum) {
            remote_stack_minimum = free_stack;
            ESP_LOGI(TAG, "Remote worker minimum stack: %u bytes", free_stack);
        }
        remote_backoff = result ? (remote_backoff < 30 ? remote_backoff * 2 : 60) : 1;
        unsigned retry = telegram_retry_after();
        next_remote_poll = esp_timer_get_time() / 1000000 + (retry > remote_backoff ? retry : remote_backoff);
    } else if (job == CONFIRM) {
        if (destination_saved) {
            saved = change.next;
            ++destination_revision;
            next_remote_poll = 0;
            remote_backoff = 1;
            delivery = "none";
            mbedtls_platform_zeroize(&pairing, sizeof(pairing));
            // Keep the specific result so the dashboard can explain a failed
            // warning to the previous chat instead of showing a plain success.
            status = result;
            change_notice = !strcmp(result, "saved") ? "completed" : "preview_failed";
            ESP_LOGI(TAG, "Telegram destination saved");
        } else {
            status = result;
            change_notice = !strcmp(result, "storage") ? "storage" : "failed";
        }
    } else if (job != SAVED_TEST) {
        pairing = working;
        if (pairing.phase == IDLE) {
            mbedtls_platform_zeroize(&pairing, sizeof(pairing));
        }
    }
    mbedtls_platform_zeroize(&working, sizeof(working));
    mbedtls_platform_zeroize(&change, sizeof(change));
    if (job != NOTIFICATION && job != REMOTE && job != CONFIRM) status = result;
    expire_pairing();
}

static void worker(void *arg)
{
    (void)arg;
    xSemaphoreTake(mutex, portMAX_DELAY);
    run_job(operation);
    // Claim the job before advertising an idle worker, even if a valid
    // response arrived at the same instant as the notification.
    operation = atomic_exchange(&after_poll, NONE);
    if (operation != NONE) {
        run_job(operation);
        operation = NONE;
    }
    xSemaphoreGive(mutex);
    vTaskDelete(NULL);
}

static esp_err_t start_operation(enum operation job)
{
    if (job != NOTIFICATION && job != REMOTE && job != CONFIRM) status = "working";
    if (operation == REMOTE) {
        atomic_store(&after_poll, job);
        return ESP_OK;
    }
    operation = job;
    if (xTaskCreate(worker, "telegram", job == REMOTE ? 12288 : 6144, NULL, tskIDLE_PRIORITY + 1, NULL) == pdPASS) {
        return ESP_OK;
    }
    mbedtls_platform_zeroize(new_token, sizeof(new_token));
    mbedtls_platform_zeroize(&confirm_job, sizeof(confirm_job));
    operation = NONE;
    if (job != NOTIFICATION && job != REMOTE) status = "unavailable";
    return ESP_ERR_NO_MEM;
}

esp_err_t telegram_settings_command(const char *command)
{
    if (!mutex) {
        return ESP_ERR_NO_MEM;
    }
    if (!strncmp(command, "language ", 9)) return save_language(command + 9);
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (!worker_available()) {
        goto done;
    }
    expire_pairing();

    if (!strcmp(command, "begin") || !strncmp(command, "begin ", 6)) {
        const char *token = command[5] == '\0' ? saved.token : command + 6;
        if (!valid_token(token)) {
            result = ESP_ERR_INVALID_ARG;
        } else {
            snprintf(new_token, sizeof(new_token), "%s", token);
            result = start_operation(BEGIN);
        }
    } else if (!strcmp(command, "lookup") && pairing.phase == WAITING) {
        result = start_operation(LOOKUP);
    } else if (!strcmp(command, "retry") && pairing.phase == FOUND) {
        result = start_operation(RETRY_TEST);
    } else if (!strcmp(command, "test") && saved.chat[0] && pairing.phase == IDLE) {
        result = start_operation(SAVED_TEST);
    } else if (!strcmp(command, "confirm") && pairing.phase == REVIEW) {
        // The previous chat is warned and the new chat saved in the Telegram
        // worker: the HTTP handler must not wait on network round trips.
        confirm_job.previous = saved;
        confirm_job.next = pairing.destination;
        result = start_operation(CONFIRM);
        if (result != ESP_OK) {
            mbedtls_platform_zeroize(&confirm_job, sizeof(confirm_job));
            status = "unavailable";
        }
    } else if (!strcmp(command, "cancel")) {
        mbedtls_platform_zeroize(&pairing, sizeof(pairing));
        status = "ready";
        result = ESP_OK;
    }

done:
    xSemaphoreGive(mutex);
    return result;
}

uint32_t telegram_destination_revision(void)
{
    if (!mutex) return 0;
    xSemaphoreTake(mutex, portMAX_DELAY);
    uint32_t revision = destination_revision;
    xSemaphoreGive(mutex);
    return revision;
}

uint32_t telegram_private_revision(const telegram_destination_t *expected)
{
    if (!mutex) return 0;
    xSemaphoreTake(mutex, portMAX_DELAY);
    bool eligible = !strcmp(saved.kind, "private") && saved.chat[0] && !strcmp(saved.chat, saved.user)
        && (!expected || !memcmp(expected, &saved, sizeof(saved)));
    uint32_t revision = eligible ? destination_revision : 0;
    xSemaphoreGive(mutex);
    return revision;
}

static esp_err_t send_notification(uint32_t revision, const char *message, receipt_slot_t *slot, uint32_t *ticket)
{
    if (slot && !ticket) return ESP_ERR_INVALID_ARG;
    if (!mutex || !revision) return ESP_ERR_NOT_FOUND;
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t result = ESP_ERR_NOT_FOUND;
    if (revision == destination_revision) {
        result = ESP_ERR_INVALID_STATE;
        expire_pairing();
        if (worker_available() && pairing.phase == IDLE && telegram_clock_ready()) {
            snprintf(notification_text, sizeof(notification_text), "%s", message);
            delivery = "sending";
            result = start_operation(NOTIFICATION);
            if (result == ESP_OK) {
                current_receipt = slot;
                if (slot) {
                    if (!++receipt_sequence) ++receipt_sequence;
                    slot->ticket = *ticket = receipt_sequence;
                    slot->result = (telegram_receipt_t){.state = TG_RECEIPT_PENDING};
                }
            }
            if (result != ESP_OK) {
                delivery = "unavailable";
                mbedtls_platform_zeroize(notification_text, sizeof(notification_text));
            }
        }
    }
    xSemaphoreGive(mutex);
    return result;
}

esp_err_t telegram_send_notification(uint32_t revision, const char *message)
{
    return send_notification(revision, message, NULL, NULL);
}

esp_err_t telegram_send_tracked_notification(uint32_t revision, const char *message, uint32_t *ticket)
{
    return send_notification(revision, message, &restart_receipt, ticket);
}

esp_err_t telegram_send_alert(uint32_t revision, const char *message, uint32_t *ticket)
{
    return send_notification(revision, message, &alert_receipt, ticket);
}

unsigned telegram_settings_min_stack(void)
{
    if (!mutex) return 0;
    xSemaphoreTake(mutex, portMAX_DELAY);
    unsigned minimum = remote_stack_minimum == UINT32_MAX ? 0 : remote_stack_minimum;
    xSemaphoreGive(mutex);
    return minimum;
}

telegram_receipt_t telegram_notification_receipt(uint32_t ticket)
{
    telegram_receipt_t result = {.state = TG_RECEIPT_UNKNOWN};
    if (!mutex) return result;
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (ticket && ticket == restart_receipt.ticket) result = restart_receipt.result;
    if (ticket && ticket == alert_receipt.ticket) result = alert_receipt.result;
    xSemaphoreGive(mutex);
    return result;
}

const char *telegram_notification_result(void)
{
    if (!mutex) return "unavailable";
    xSemaphoreTake(mutex, portMAX_DELAY);
    const char *result = delivery;
    xSemaphoreGive(mutex);
    return result;
}

bool telegram_destination_get(telegram_destination_t *destination)
{
    if (!mutex) { memset(destination, 0, sizeof(*destination)); return false; }
    xSemaphoreTake(mutex, portMAX_DELAY);
    *destination = saved;
    xSemaphoreGive(mutex);
    return destination->chat[0] != '\0';
}

void telegram_settings_tick(int64_t seconds, bool connected)
{
    if (!connected) return;
    // Once started, lwIP owns retries and resynchronization. Do not restart
    // the client every second, or on every brief Wi-Fi interruption.
    if (clock_start_pending && seconds >= next_clock_start) {
        if (esp_netif_sntp_start() == ESP_OK) clock_start_pending = false;
        else next_clock_start = seconds + 30;
    }
    if (!telegram_clock_ready()) return;
    telegram_destination_t destination;
    if (!telegram_destination_get(&destination) || !telegram_remote_needs_service(&destination)) return;
    xSemaphoreTake(mutex, portMAX_DELAY);
    if (operation == NONE) expire_pairing();
    if (operation == NONE && pairing.phase == IDLE && seconds >= next_remote_poll) {
        if (start_operation(REMOTE) != ESP_OK) next_remote_poll = seconds + 10;
    }
    xSemaphoreGive(mutex);
}
