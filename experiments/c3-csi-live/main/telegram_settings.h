/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "nvs.h"
#include "telegram_api.h"
#include "telegram_locale.h"

void telegram_settings_init(nvs_handle_t nvs);
bool telegram_configured(void);
telegram_language_t telegram_settings_language(void);
void telegram_settings_status(char *body, size_t capacity);
esp_err_t telegram_settings_command(const char *command);

enum { TG_NOTIFICATION_SIZE = 896 };
bool telegram_clock_ready(void);
uint32_t telegram_destination_revision(void);
uint32_t telegram_private_revision(const telegram_destination_t *expected);
esp_err_t telegram_send_notification(uint32_t destination_revision, const char *message);
const char *telegram_notification_result(void);

bool telegram_destination_get(telegram_destination_t *destination);
void telegram_settings_tick(int64_t seconds, bool connected);
bool telegram_poll_interrupted(void);
unsigned telegram_settings_min_stack(void);

// The restart and automatic alert producers each retain one independent receipt.
typedef enum { TG_RECEIPT_UNKNOWN, TG_RECEIPT_PENDING, TG_RECEIPT_ACCEPTED, TG_RECEIPT_FAILED } telegram_receipt_state_t;
typedef struct {
    telegram_receipt_state_t state;
    const char *error;
    int64_t retry_at, accepted_utc;
} telegram_receipt_t;
esp_err_t telegram_send_tracked_notification(uint32_t revision, const char *message, uint32_t *ticket);
esp_err_t telegram_send_alert(uint32_t revision, const char *message, uint32_t *ticket);
telegram_receipt_t telegram_notification_receipt(uint32_t ticket);
