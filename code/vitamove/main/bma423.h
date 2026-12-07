#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#define BMA423_FEATURE_CONFIG_SIZE  6144

// Bosch feature-engine firmware (bma423_feature_config.c)
extern const uint8_t bma423_feature_config[BMA423_FEATURE_CONFIG_SIZE];

// Initialize BMA423 in indicated I2C bus:
//  - Check chip ID (0x13)
//  - Load the feature engine (Bosch firmware) unless it is already running,
//    which keeps the step count across an ESP32 restart
//  - Configure range ±ACCEL_RANGE_G (app_config.h) and ODR 100Hz
//  - Activate accelerometer and the built-in step counter
// If only the feature engine fails, it still returns ESP_OK: raw readings
// (activity, falls) work and bma423_steps_available() is false.
esp_err_t bma423_init(i2c_master_bus_handle_t bus);

// Read raw acceleration from three axis (ACCEL_LSB_PER_G counts per g)
esp_err_t bma423_read_accel(int16_t *x, int16_t *y, int16_t *z);

// Built-in step counter
bool bma423_steps_available(void);
// Steps counted by the sensor since its counter last started (firmware load
// or sensor power-up). It is updated in small batches, not every step.
esp_err_t bma423_read_steps(uint32_t *steps);
