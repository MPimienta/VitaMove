#pragma once

#include <stdbool.h>
#include "esp_err.h"

// Recording, push-to-talk
void task_microphone(void *pvParameters);

// Alternate recording: a touch starts and the next one stops 
// Returns ESP_ERR_INVALID_STATE if microphone task has not started yet
esp_err_t mic_toggle_recording(void);

// True while the microphone is recording (To show in the GUI)
bool mic_is_recording(void);
