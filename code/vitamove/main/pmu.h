#pragma once

#include "esp_err.h"
#include "driver/i2c_master.h"

extern i2c_master_dev_handle_t pmu_dev_handle;   // AXP202 (used by Task 8)

// Turn on minimum rails of AXP202 for display
esp_err_t pmu_init(void);
