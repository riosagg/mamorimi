/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

#include <stddef.h>

#include "esp_err.h"
#include "notification_rules.h"
#include "detection_history.h"
#include "measurement.h"
#include "nvs.h"

void notification_monitor_init(nvs_handle_t nvs);
idle_diagnostics_t notification_monitor_sample(const measurement_snapshot_t *sample, bool notify_ready);
esp_err_t notification_monitor_save(const notification_config_t *config);
esp_err_t notification_travel_parse_save(const char *body, size_t length);
uint32_t notification_travel_until(void);
void notification_monitor_status(char *body, size_t size);
// Reads all three histories and returns the signal mask for brief replies from the same snapshot.
unsigned notification_history_get(int64_t second, detection_summary_t *summary);

uint32_t notification_settings_get(notification_config_t *config, uint32_t *until, bool *announce);
esp_err_t notification_monitor_update(const notification_config_t *config, uint32_t expected_revision);
esp_err_t notification_travel_update(uint32_t until, bool announce, uint32_t expected_revision);

typedef struct {
    notification_plan_t plan;
    notification_config_t previous;
    uint32_t revision;
    bool legacy;
} notification_snapshot_t;

void notification_plan_get(notification_snapshot_t *snapshot, uint32_t *until, bool *announce);
esp_err_t notification_plan_save(const notification_plan_t *next, uint32_t revision, bool migrate);

esp_err_t notification_plan_parse_save(const char *body, size_t length);
