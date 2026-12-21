/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "nvs.h"
#include "telegram_api.h"
#include "telegram_locale.h"

esp_err_t telegram_remote_init(nvs_handle_t storage);
esp_err_t telegram_remote_prepare_pairing(const telegram_destination_t *previous, const telegram_destination_t *next);
void telegram_remote_destination_changed(void);
bool telegram_remote_enabled(const telegram_destination_t *destination);
bool telegram_remote_needs_service(const telegram_destination_t *destination);
esp_err_t telegram_remote_control(const telegram_destination_t *destination, const char *command);
void telegram_remote_status(const telegram_destination_t *destination, char *body, size_t size);
uint64_t telegram_log_grant(const telegram_destination_t *destination);
const char *telegram_send_log(const telegram_destination_t *destination, telegram_language_t language,
                              unsigned hours, int64_t requested, uint64_t grant);
const char *telegram_remote_poll(const telegram_destination_t *destination);
bool telegram_device_status(telegram_language_t language, char *body, size_t size);
