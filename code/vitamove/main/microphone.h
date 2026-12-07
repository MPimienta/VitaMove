#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Starts the push-to-talk microphone task.
// Call after init_i2s_mic(). Returns ESP_ERR_INVALID_STATE if the I2S channel
// was not created (the mic then stays disabled instead of failing on every tap)
// and ESP_ERR_NO_MEM if the task could not be created.
esp_err_t mic_start(void);

// Alternate recording: a touch starts and the next one stops.
// Taps closer together than MIC_TAP_DEBOUNCE_MS are ignored (touch bounce).
// Call it from task context (e.g. an LVGL event callback), not from an ISR.
// Returns ESP_ERR_INVALID_STATE if mic_start() has not succeeded.
esp_err_t mic_toggle_recording(void);

// True while the microphone is recording (to show in the GUI)
bool mic_is_recording(void);
