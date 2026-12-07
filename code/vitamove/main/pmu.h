#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

extern i2c_master_dev_handle_t pmu_dev_handle;   // AXP202 (used by Task 8)

// Turn on minimum rails of AXP202 for display
esp_err_t pmu_init(void);

// Reads one AXP202 register (diagnostics)
esp_err_t pmu_read(uint8_t reg, uint8_t *val);

// Audio amplifier rails (AXP202 LDO4 on V3, LDO3 on V1; both 3.3 V):
// on while a sound plays
esp_err_t pmu_set_audio_power(bool on);
