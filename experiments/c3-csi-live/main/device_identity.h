/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

enum { DEVICE_ID_LENGTH=12, DEVICE_HOST_LENGTH=22, DEVICE_URL_LENGTH=40, DEVICE_AP_LENGTH=16 };
esp_err_t device_identity_init(void);
void device_identity_format(const uint8_t sta[6], const uint8_t ap[6]);
const char *device_id(void);
const char *device_hostname(void);
const char *device_url(void);
const char *device_ap_name(void);
bool device_request_origin(const char *host, const char *origin, const char *ip, bool setup);
