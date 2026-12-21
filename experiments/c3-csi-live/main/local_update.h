/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include "sdkconfig.h"

#if CONFIG_CSI_LIVE_LOCAL_UPDATE
#include <stdbool.h>
#include "esp_http_server.h"

const char *local_update_version(void);
esp_err_t local_update_upload(httpd_req_t *req);
void local_update_check_boot(void);
void local_update_confirm_boot(bool network_ready);
void local_update_fail_boot(void);
#endif
