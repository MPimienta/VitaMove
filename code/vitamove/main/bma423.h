#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

// Initialize BMA423 in indicated I2C bus:
//  - Check chip ID (0x13)
//  - Configure range +-2g and ODR 100Hz
//  - Activate accelerometer
esp_err_t bma423_init(i2c_master_bus_handle_t bus);

// Read raw acceleration from three axis 
esp_err_t bma423_read_accel(int16_t *x, int16_t *y, int16_t *z);
