/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once
#include "esp_event.h"
#include "esp_http_server.h"
#include "wifi_settings.h"

typedef enum { SETUP_STAY, SETUP_RETURN_TO_MEASUREMENT, SETUP_WAIT_FOR_BUTTON } setup_exit_t;
esp_err_t setup_network_init(nvs_handle_t, const wifi_config_t *, bool configured, wifi_direct_mode_t);
void setup_network_event(esp_event_base_t, int32_t, void *);
esp_err_t setup_network_accept(httpd_handle_t, int socket);
void setup_network_start_portal(void);
esp_err_t setup_network_probe_handler(httpd_req_t *);
// Both buffers belong to the handler and must live until its response has been sent.
bool setup_network_bootstrap(httpd_req_t *, char csrf[33], char cookie_header[128]);
bool setup_network_reader(httpd_req_t *);
bool setup_network_writer(httpd_req_t *);
void setup_network_activity(void);
bool setup_network_registered(void);
esp_err_t setup_network_handler(httpd_req_t *);
esp_err_t setup_direct_handler(httpd_req_t *);
esp_err_t setup_direct_credentials(wifi_credentials_t *);
esp_err_t setup_network_cancel_handler(httpd_req_t *);
esp_err_t setup_network_finish_handler(httpd_req_t *);
setup_exit_t setup_network_tick(void);
