/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "local_update.h"

#if CONFIG_CSI_LIVE_LOCAL_UPDATE
#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE || !CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT || !CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME
#error "Local updates require signed application verification and bootloader rollback"
#endif

#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"

enum { SECTOR_BYTES = 4096, BOOT_TIMEOUT_US = 120000000, UPLOAD_TIMEOUT_US = 180000000 };

static const char *TAG = "local_update";
static bool restart_pending;          // Serialized by the dashboard HTTP server.
static int64_t validation_deadline;   // Accessed by the main task.

static bool release_version(const char version[32])
{
    // A fixed width permits ordering without an irreversible eFuse counter.
    if (memcmp(version, "ota-", 4) || version[12] != '-' || version[15]) return false;
    for (size_t i = 4; i < 15; ++i) {
        if (i != 12 && (version[i] < '0' || version[i] > '9')) return false;
    }
    return true;
}

const char *local_update_version(void)
{
    const char *version = esp_app_get_description()->version;
    return release_version(version) ? version : "";
}

static esp_err_t reject(httpd_req_t *req, const char *status, const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_sendstr(req, body);
    // Close the socket without draining an incomplete or rejected upload.
    return ESP_FAIL;
}

static void restart(void *arg)
{
    (void)arg;
    esp_restart();
}

esp_err_t local_update_upload(httpd_req_t *req)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *slot = esp_ota_get_next_update_partition(running);
    esp_ota_img_states_t state;
    if (restart_pending || (esp_ota_get_state_partition(running, &state) == ESP_OK &&
                            state == ESP_OTA_IMG_PENDING_VERIFY)) {
        return reject(req, "409 Conflict", "{\"error\":\"busy\"}");
    }
    if (!slot || slot->address == running->address || !*local_update_version()) {
        return reject(req, "503 Service Unavailable", "{\"error\":\"unavailable\"}");
    }
    char content_type[32];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strcmp(content_type, "application/octet-stream")) {
        return reject(req, "415 Unsupported Media Type", "{\"error\":\"file\"}");
    }
    const size_t length = req->content_len;
    if (length < 2 * SECTOR_BYTES || length > slot->size || length % SECTOR_BYTES) {
        return reject(req, "400 Bad Request", "{\"error\":\"file\"}");
    }

    uint8_t *buffer = malloc(SECTOR_BYTES);
    esp_ota_handle_t upload;
    if (!buffer || esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &upload) != ESP_OK) {
        free(buffer);
        return reject(req, "503 Service Unavailable", "{\"error\":\"unavailable\"}");
    }
    size_t remaining = length;
    const int64_t deadline = esp_timer_get_time() + UPLOAD_TIMEOUT_US;
    while (remaining && esp_timer_get_time() < deadline) {
        const size_t limit = remaining < SECTOR_BYTES ? remaining : SECTOR_BYTES;
        int count = httpd_req_recv(req, (char *)buffer, limit);
        if (count <= 0 || esp_ota_write(upload, buffer, count) != ESP_OK) break;
        remaining -= count;
    }
    free(buffer);
    if (remaining) {
        esp_ota_abort(upload);
        return reject(req, "400 Bad Request", "{\"error\":\"incomplete\"}");
    }

    // IDF verifies the image and requires a signature matching the running app.
    if (esp_ota_end(upload) != ESP_OK) {
        return reject(req, "422 Unprocessable Content", "{\"error\":\"file\"}");
    }
    esp_image_metadata_t image;
    const esp_partition_pos_t position = {.offset = slot->address, .size = slot->size};
    esp_app_desc_t next;
    const esp_app_desc_t *current = esp_app_get_description();
    if (esp_image_get_metadata(&position, &image) != ESP_OK ||
        ((image.image_len + SECTOR_BYTES - 1) / SECTOR_BYTES + 1) * SECTOR_BYTES != length ||
        esp_ota_get_partition_description(slot, &next) != ESP_OK ||
        memcmp(next.project_name, current->project_name, sizeof(next.project_name)) ||
        !release_version(next.version)) {
        return reject(req, "422 Unprocessable Content", "{\"error\":\"file\"}");
    }
    if (strcmp(next.version, current->version) <= 0) {
        return reject(req, "409 Conflict", "{\"error\":\"version\"}");
    }

    esp_timer_handle_t timer;
    const esp_timer_create_args_t args = {.callback = restart, .name = "local-update"};
    if (esp_timer_create(&args, &timer) != ESP_OK) {
        return reject(req, "503 Service Unavailable", "{\"error\":\"unavailable\"}");
    }
    if (esp_ota_set_boot_partition(slot) != ESP_OK) {
        esp_timer_delete(timer);
        return reject(req, "500 Internal Server Error", "{\"error\":\"unavailable\"}");
    }
    restart_pending = true;
    httpd_resp_set_status(req, "202 Accepted");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_send(req, NULL, 0);
    if (esp_timer_start_once(timer, 1000000) != ESP_OK) esp_restart();
    return ESP_FAIL;
}

void local_update_check_boot(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        validation_deadline = esp_timer_get_time() + BOOT_TIMEOUT_US;
    }
}

void local_update_fail_boot(void)
{
    if (!validation_deadline) return;
    ESP_LOGW(TAG, "New firmware failed its startup check");
    esp_ota_mark_app_invalid_rollback_and_reboot();
    // The bootloader also rolls back an unconfirmed image on restart.
    esp_restart();
}

void local_update_confirm_boot(bool network_ready)
{
    if (!validation_deadline) return;
    if (esp_timer_get_time() >= validation_deadline) local_update_fail_boot();
    if (!network_ready) return;
    ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
    validation_deadline = 0;
    ESP_LOGI(TAG, "New firmware started and rejoined Wi-Fi");
}
#endif
