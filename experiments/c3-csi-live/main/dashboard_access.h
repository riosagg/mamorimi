/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "nvs.h"

enum { DASH_KEY_HEX = 32, DASH_PASSWORD_MIN_CHARS = 12, DASH_PASSWORD_MAX_BYTES = 72 };

typedef struct {
    const unsigned char *cert;
    size_t cert_length;
    const unsigned char *key;
    size_t key_length;
} dashboard_tls_t;

esp_err_t dashboard_access_init(nvs_handle_t store, nvs_handle_t identity_store);
esp_err_t dashboard_tls_get(dashboard_tls_t *tls);
esp_err_t dashboard_ap_password(char output[static DASH_KEY_HEX + 1]);
esp_err_t dashboard_direct_password(char output[static DASH_KEY_HEX + 1]);
bool dashboard_password_set(void);
bool dashboard_new_password_valid(const char *password, size_t length);
esp_err_t dashboard_password_save(const char *password, size_t length);
bool dashboard_password_matches(const char *password, size_t length);
bool dashboard_password_verify(const char *password, size_t length, unsigned *elapsed_us);
bool dashboard_password_benchmark(unsigned *elapsed_us);
void dashboard_session_start(char output[static DASH_KEY_HEX + 1]);
bool dashboard_session_matches(const char *cookies);
void dashboard_session_end(const char *cookies);

bool dashboard_fingerprint(char output[65]);
