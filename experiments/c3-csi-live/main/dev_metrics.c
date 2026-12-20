/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include "dev_metrics.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "driver/temperature_sensor.h"
#include "esp_ipc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

_Static_assert(sizeof(configRUN_TIME_COUNTER_TYPE) == 8, "Long tests need 64-bit run time counters");
_Static_assert(configNUMBER_OF_CORES == 1 || configNUMBER_OF_CORES == 2, "Expected one or two cores");

typedef struct {
    int64_t time_us;
    uint64_t idle_us;
} core_sample_t;

static void sample_core(void *arg)
{
    core_sample_t *sample = arg;
    sample->idle_us = ulTaskGetIdleRunTimeCounterForCore(xPortGetCoreID());
    sample->time_us = esp_timer_get_time();
}

// Return tenths of a percent. Each core has its own timestamps to exclude
// variation in the time it takes to dispatch the IPC callback.
static bool cpu_usage(unsigned busy[configNUMBER_OF_CORES], int64_t *window_ms)
{
    static core_sample_t previous[configNUMBER_OF_CORES];
    static bool ready;
    core_sample_t now[configNUMBER_OF_CORES];
    for (int i = 0; i < configNUMBER_OF_CORES; ++i) {
#if configNUMBER_OF_CORES > 1
        // FreeRTOS credits idle time on switch-out. Run briefly on the other
        // core so an uninterrupted idle task cannot look like a busy core.
        if (i != xPortGetCoreID()) {
            if (esp_ipc_call_blocking(i, sample_core, &now[i]) != ESP_OK) {
                ready = false;
                return false;
            }
            continue;
        }
#endif
        sample_core(&now[i]);
    }

    bool valid = ready;
    for (int i = 0; i < configNUMBER_OF_CORES && valid; ++i) {
        int64_t elapsed = now[i].time_us - previous[i].time_us;
        if (elapsed <= 0 || now[i].idle_us < previous[i].idle_us) {
            valid = false;
            break;
        }
        if (elapsed < 100000) return false; // Keep the baseline for rapid polls.
        uint64_t idle = now[i].idle_us - previous[i].idle_us;
        // Allow a small skew between reading the counter and the clock.
        if (idle > (uint64_t)elapsed + 1000) {
            valid = false;
            break;
        }
        uint64_t active = idle < (uint64_t)elapsed ? (uint64_t)elapsed - idle : 0;
        busy[i] = (unsigned)((active * 1000 + elapsed / 2) / elapsed);
    }
    *window_ms = (now[0].time_us - previous[0].time_us) / 1000;
    memcpy(previous, now, sizeof(previous));
    ready = true;
    return valid;
}

static bool chip_temperature(int *tenths)
{
    static temperature_sensor_handle_t sensor;
    if (!sensor) {
        temperature_sensor_config_t config = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&config, &sensor) != ESP_OK) return false;
    }
    if (temperature_sensor_enable(sensor) != ESP_OK) return false;
    float celsius;
    esp_err_t status = temperature_sensor_get_celsius(sensor, &celsius);
    if (temperature_sensor_disable(sensor) != ESP_OK || status != ESP_OK ||
        !isfinite(celsius) || celsius < -40 || celsius > 125) return false;
    *tenths = (int)(celsius * 10 + (celsius < 0 ? -0.5f : 0.5f));
    return true;
}

// Keep floating-point printf out of the console path.
static void decimal(char out[8], int16_t tenths)
{
    unsigned value = tenths < 0 ? -tenths : tenths;
    snprintf(out, 8, "%s%u.%u", tenths < 0 ? "-" : "", value / 10, value % 10);
}

void dev_metrics_json(char out[DEV_METRICS_JSON_SIZE])
{
    char total[8] = "null", cores[2][8] = {"null", "null"}, window[24] = "null", temp[8] = "null";
    unsigned busy[configNUMBER_OF_CORES];
    int64_t window_ms;
    if (cpu_usage(busy, &window_ms)) {
        unsigned sum = 0;
        for (int i = 0; i < configNUMBER_OF_CORES; ++i) {
            decimal(cores[i], busy[i]);
            sum += busy[i];
        }
        decimal(total, (sum + configNUMBER_OF_CORES / 2) / configNUMBER_OF_CORES);
        snprintf(window, sizeof(window), "%" PRId64, window_ms);
    }
    int temperature;
    if (chip_temperature(&temperature)) decimal(temp, temperature);
    snprintf(out, DEV_METRICS_JSON_SIZE,
             ",\"cpuPercent\":%s,\"cpuCorePercent\":[%s%s%s],\"cpuWindowMs\":%s,\"chipTempC\":%s",
             total, cores[0], configNUMBER_OF_CORES == 2 ? "," : "",
             configNUMBER_OF_CORES == 2 ? cores[1] : "", window, temp);
}
