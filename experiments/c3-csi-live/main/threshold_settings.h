#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "nvs.h"
#include "detection_decision.h"

enum { MOTION_LIMIT_DEFAULT = 40 };
esp_err_t threshold_settings_init(nvs_handle_t storage);
bool thresholds_valid(thresholds_t values);
bool threshold_settings_parse(const char *body, size_t length, thresholds_t *values, uint32_t *expected);
uint32_t threshold_settings_get(thresholds_t *values);
esp_err_t threshold_settings_save(thresholds_t values, uint32_t expected_revision);
