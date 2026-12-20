/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "dev_metrics.h"
#include "driver/temperature_sensor.h"
#include "esp_ipc.h"
#include "freertos/idf_additions.h"

static int current_core;
static int64_t now_us = 1000000;
static uint64_t idle[2];
static bool ipc_failed, enabled, read_failed;
static int installs;
static float temperature = 43.25f;

int xPortGetCoreID(void) { return current_core; }
int64_t esp_timer_get_time(void) { return now_us + current_core * 40; }
uint64_t ulTaskGetIdleRunTimeCounterForCore(int core)
{
    assert(core == current_core);
    return idle[core];
}

esp_err_t esp_ipc_call_blocking(uint32_t core, void (*callback)(void *), void *arg)
{
    assert(configNUMBER_OF_CORES == 2 && core == 1 && current_core == 0);
    if (ipc_failed) return ESP_FAIL;
    current_core = 1;
    callback(arg);
    current_core = 0;
    return ESP_OK;
}

esp_err_t temperature_sensor_install(const temperature_sensor_config_t *config, temperature_sensor_handle_t *out)
{
    assert(config->low == -10 && config->high == 80);
    if (++installs == 1) return ESP_ERR_NO_MEM;
    *out = &temperature;
    return ESP_OK;
}

esp_err_t temperature_sensor_enable(temperature_sensor_handle_t sensor)
{
    assert(sensor == &temperature && !enabled);
    enabled = true;
    return ESP_OK;
}

esp_err_t temperature_sensor_get_celsius(temperature_sensor_handle_t sensor, float *celsius)
{
    assert(sensor == &temperature && enabled);
    if (read_failed) return ESP_FAIL;
    *celsius = temperature;
    return ESP_OK;
}

esp_err_t temperature_sensor_disable(temperature_sensor_handle_t sensor)
{
    assert(sensor == &temperature && enabled);
    enabled = false;
    return ESP_OK;
}

static void check(const char *one, const char *two, const char *mean, const char *ms, const char *temp)
{
    char actual[DEV_METRICS_JSON_SIZE], expected[256];
    dev_metrics_json(actual);
    assert(!enabled && current_core == 0);
    snprintf(expected, sizeof(expected),
             ",\"cpuPercent\":%s,\"cpuCorePercent\":[%s%s%s],\"cpuWindowMs\":%s,\"chipTempC\":%s",
             configNUMBER_OF_CORES == 1 ? one : mean, one,
             configNUMBER_OF_CORES == 1 ? "" : ",", configNUMBER_OF_CORES == 1 ? "" : two, ms, temp);
    if (strcmp(actual, expected)) fprintf(stderr, "Got %s, expected %s\n", actual, expected);
    assert(!strcmp(actual, expected));
}

int main(void)
{
    check("null", "null", "null", "null", "null"); // No baseline and install failed.
    now_us += 50000;
    check("null", "null", "null", "null", "43.3"); // Short poll preserves baseline.
    now_us += 950000;
    idle[0] += 750000;
    idle[1] += 1000000;
    temperature = -0.5f;
    check("25.0", "0.0", "12.5", "1000", "-0.5");

    // Both elapsed time and idle time exceed the 32-bit microsecond limit.
    now_us += 12000000000LL;
    idle[0] += 6000000000ULL;
    idle[1] += 9000000000ULL;
    read_failed = true;
    check("50.0", "25.0", "37.5", "12000000", "null");
    now_us += 100000;
    idle[1] += 100000;
    read_failed = false;
    temperature = NAN;
    check("100.0", "0.0", "50.0", "100", "null");

    now_us += 1000000;
    idle[0] = 0;
    temperature = 0;
    check("null", "null", "null", "null", "0.0");
    now_us += 1000000;
    idle[0] += 1000001; // One microsecond of timer skew.
    check("0.0", "100.0", "50.0", "1000", "0.0");
#if configNUMBER_OF_CORES == 2
    ipc_failed = true;
    now_us += 1000000;
    check("null", "null", "null", "null", "0.0");
    ipc_failed = false;
    now_us += 1000000;
    check("null", "null", "null", "null", "0.0");
    now_us += 1000000;
    check("100.0", "100.0", "100.0", "1000", "0.0");
#endif
    assert(installs == 2);
    printf("USB metrics verified: %d core(s), 64-bit counters, sample validity and sensor recovery.\n",
           configNUMBER_OF_CORES);
    return 0;
}
