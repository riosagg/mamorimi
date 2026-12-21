/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "recovery.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "telegram_settings.h"

static const char *TAG = "power_recovery";
static SemaphoreHandle_t mutex;
// This gate only controls notifications. Local measurements run independently
// of wall clock synchronization and Telegram delivery.
static recovery_state_t state;
static uint32_t recipient, ticket, link_epoch;
static int64_t next_attempt;
static unsigned retry_seconds;
static const char *notice = "none";
static bool pending;

esp_err_t power_recovery_init(void)
{
    if (!mutex) mutex = xSemaphoreCreateMutex();
    if (!mutex) return ESP_ERR_NO_MEM;
    xSemaphoreTake(mutex, portMAX_DELAY);
    recovery_state_init(&state);
    link_epoch = 0;
    recipient = telegram_destination_revision();
    ticket = 0;
    next_attempt = 0;
    retry_seconds = 30;
    pending = recipient != 0;
    notice = pending ? "waiting" : "unregistered";
    xSemaphoreGive(mutex);
    ESP_LOGI(TAG, "Restart recovery initialized; saved destination %s", recipient ? "present" : "none");
    return ESP_OK;
}

static void retry_later(int64_t seconds, int64_t provider_retry)
{
    next_attempt = seconds + retry_seconds;
    if (provider_retry > next_attempt) next_attempt = provider_retry;
    if (retry_seconds < 300) retry_seconds = retry_seconds < 150 ? retry_seconds * 2 : 300;
    notice = "retry";
}

bool power_recovery_tick(int64_t seconds, uint32_t epoch, bool connected, bool clock, bool observed)
{
    if (!mutex) return false;
    xSemaphoreTake(mutex, portMAX_DELAY);
    recovery_phase_t previous = state.phase;
    // A disconnect and reconnect can occur between two notification ticks.
    if (epoch != link_epoch) {
        recovery_state_restart(&state);
        link_epoch = epoch;
    }
    bool ready = recovery_state_step(&state, seconds, connected, clock, observed);
    if (state.phase != previous) {
        ESP_LOGI(TAG, "Recovery state: %s", recovery_phase_name(state.phase));
    }
    if (pending && telegram_destination_revision() != recipient) {
        pending = false;
        notice = "changed";
        ticket = 0;
    }
    if (pending && ticket) {
        telegram_receipt_t receipt = telegram_notification_receipt(ticket);
        if (receipt.state == TG_RECEIPT_ACCEPTED) {
            pending = false;
            notice = "accepted";
            ticket = 0;
            ESP_LOGI(TAG, "Restart notification accepted by Telegram");
        } else if (receipt.state == TG_RECEIPT_FAILED || receipt.state == TG_RECEIPT_UNKNOWN) {
            ticket = 0;
            if (receipt.error && (!strcmp(receipt.error, "token") || !strcmp(receipt.error, "telegram"))) {
                pending = false;
                notice = "failed";
            } else retry_later(seconds, receipt.retry_at);
        }
    }
    if (pending && !ticket && ready && seconds >= next_attempt) {
        char text[TG_NOTIFICATION_SIZE];
        time_t local = time(NULL) + 9 * 3600;
        struct tm date;
        gmtime_r(&local, &date);
        snprintf(text, sizeof(text), telegram_text(telegram_settings_language(), TG_TEXT_RESTART),
                 date.tm_year + 1900, date.tm_mon + 1, date.tm_mday, date.tm_hour, date.tm_min);
        esp_err_t result = telegram_send_tracked_notification(recipient, text, &ticket);
        if (result == ESP_OK) notice = "sending";
        else if (result == ESP_ERR_NOT_FOUND) { pending = false; notice = "changed"; }
        else if (result == ESP_ERR_INVALID_STATE) next_attempt = seconds + 1;
        else retry_later(seconds, 0);
    }
    xSemaphoreGive(mutex);
    return ready;
}

void power_recovery_status(recovery_status_t *status)
{
    *status = (recovery_status_t){.phase = "wifi", .notice = "unavailable"};
    if (!mutex) return;
    xSemaphoreTake(mutex, portMAX_DELAY);
    status->phase = recovery_phase_name(state.phase);
    status->notice = notice;
    status->stable_seconds = state.stable_seconds;
    xSemaphoreGive(mutex);
}
