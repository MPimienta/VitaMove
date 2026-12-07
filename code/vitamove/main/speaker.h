#pragma once

#include <stdint.h>
#include "esp_err.h"

// Speaker: MAX98357A I2S amplifier (T-Watch 2020 V3), powered by AXP202 LDO4.
// The amplifier is only powered while a sound plays, to save battery.

// Creates the I2S output channel (disabled until something plays).
// Call after pmu_init().
esp_err_t speaker_init(void);

// Plays a sine tone and returns when it has finished.
// volume_pct: 0..100 (the amp gives ~1 W at 100: start low).
// Safe to call from several tasks (they take turns).
esp_err_t speaker_beep(uint32_t freq_hz, uint32_t duration_ms, uint8_t volume_pct);

// Test: plays 3 tones (440, 880, 1760 Hz) every SPEAKER_DEBUG_TEST_PERIOD_MS.
// Does nothing if that setting is 0.
void speaker_start_test_task(void);
