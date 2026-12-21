/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "nvs.h"

typedef enum {
    USER_STORAGE_RECOVERY,
    USER_STORAGE_ACTIVATION,
    USER_STORAGE_REUSE,
    USER_STORAGE_READY,
} user_storage_status_t;

// Before READY, application code has no writable settings handles.
esp_err_t user_storage_open(nvs_handle_t *settings, nvs_handle_t *identity,
                            user_storage_status_t *status);
esp_err_t user_storage_check_legacy(void);
// The USB console calls this only in response to the activation command.
esp_err_t user_storage_activate(bool reuse_existing_key);
