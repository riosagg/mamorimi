/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "threshold_settings.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t mutex;
static nvs_handle_t storage;
static thresholds_t current = {.walk = 90, .breath = 50, .motion = MOTION_LIMIT_DEFAULT};
static uint32_t revision = 1;

bool thresholds_valid(thresholds_t values)
{
    return values.walk >= 1 && values.walk <= WALK_LIMIT_MAX && values.breath >= 1 &&
           values.breath <= BREATH_LIMIT_MAX && values.motion >= 1 && values.motion <= MOTION_LIMIT_MAX;
}

esp_err_t threshold_settings_init(nvs_handle_t nvs)
{
    storage = nvs;
    if (!mutex) mutex = xSemaphoreCreateMutex();
    if (!mutex)
        return ESP_ERR_NO_MEM;
    current = (thresholds_t){.walk = 90, .breath = 50, .motion = MOTION_LIMIT_DEFAULT};
    revision = 1;
    thresholds_t saved;
    size_t size = sizeof(saved);
    if (nvs_get_blob(storage, "thresholds_v2", &saved, &size) == ESP_OK && size == sizeof(saved) &&
        thresholds_valid(saved))
        current = saved;
    else {
        struct { unsigned walk, breath; } old;
        size = sizeof(old);
        if (nvs_get_blob(storage, "thresholds", &old, &size) == ESP_OK && size == sizeof(old)) {
            saved = (thresholds_t){.walk = old.walk, .breath = old.breath, .motion = MOTION_LIMIT_DEFAULT};
            if (thresholds_valid(saved)) current = saved;
        }
    }
    return ESP_OK;
}

uint32_t threshold_settings_get(thresholds_t *values)
{
    xSemaphoreTake(mutex, portMAX_DELAY);
    *values = current;
    uint32_t result = revision;
    xSemaphoreGive(mutex);
    return result;
}

// The revision belongs to the exact three values the dashboard loaded.
// Reject old, unversioned forms and never accept a wrapped integer.
bool threshold_settings_parse(const char *body, size_t length, thresholds_t *values, uint32_t *expected)
{
    uint32_t fields[4] = {0};
    size_t pos = 0;
    for (unsigned i = 0; i < 4; ++i) {
        if (i && (pos == length || body[pos++] != ',')) return false;
        size_t start = pos;
        while (pos < length && body[pos] >= '0' && body[pos] <= '9') {
            unsigned digit = body[pos++] - '0';
            if (fields[i] > (UINT32_MAX - digit) / 10) return false;
            fields[i] = fields[i] * 10 + digit;
        }
        if (pos == start) return false;
    }
    if (pos != length || !fields[3]) return false;
    *values = (thresholds_t){.walk=fields[0], .breath=fields[1], .motion=fields[2]};
    *expected = fields[3];
    return thresholds_valid(*values);
}

esp_err_t threshold_settings_save(thresholds_t values, uint32_t expected_revision)
{
    if (!thresholds_valid(values))
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(mutex, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    if (!expected_revision || expected_revision != revision)
        result = ESP_ERR_INVALID_STATE;
    else if (memcmp(&current, &values, sizeof(values))) {
        result = nvs_set_blob(storage, "thresholds_v2", &values, sizeof(values));
        if (result == ESP_OK)
            result = nvs_commit(storage);
        if (result == ESP_OK) {
            current = values;
            ++revision;
        }
    }
    xSemaphoreGive(mutex);
    return result;
}
