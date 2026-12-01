#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"
#include "driver/i2s_pdm.h"

// Bus and peripheral handles
extern i2c_master_bus_handle_t i2c_bus_0_handle;
extern i2c_master_bus_handle_t i2c_touch_bus_handle;
extern i2s_chan_handle_t rx_chan;   // PDM mic handle

esp_err_t init_i2c_bus(void);
esp_err_t init_i2c_touch_bus(void);
esp_err_t init_spi_bus(void);
esp_err_t init_i2s_mic(void);
void init_gpios(void);

// Check what I2C devices answer (initial diagnosis)
void scan_i2c_devices(void);
