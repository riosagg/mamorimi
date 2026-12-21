/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

typedef enum {
    STORAGE_KEY_EMPTY,
    STORAGE_KEY_PROTECTED,
    STORAGE_KEY_UNAVAILABLE,
} storage_key_state_t;

storage_key_state_t storage_key_state(void);
esp_err_t storage_key_provision(void);
esp_err_t storage_key_mount(const char *partition);
