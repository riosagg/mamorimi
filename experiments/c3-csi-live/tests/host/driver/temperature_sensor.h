#pragma once
#include "mock.h"

typedef struct { int low, high; } temperature_sensor_config_t;
typedef void *temperature_sensor_handle_t;
#define TEMPERATURE_SENSOR_CONFIG_DEFAULT(lo, hi) {lo, hi}
esp_err_t temperature_sensor_install(const temperature_sensor_config_t *config, temperature_sensor_handle_t *out);
esp_err_t temperature_sensor_enable(temperature_sensor_handle_t sensor);
esp_err_t temperature_sensor_get_celsius(temperature_sensor_handle_t sensor, float *celsius);
esp_err_t temperature_sensor_disable(temperature_sensor_handle_t sensor);
