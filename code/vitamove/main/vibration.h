#pragma once

#include <stdint.h>
#include "esp_err.h"

// ============================================================================
// VIBRATION MOTOR (MOTOR_PIN, GPIO configured as output in init_gpios())
// Patterns run on an esp_timer, so the caller never blocks.
// ============================================================================

// Creates the timer. Call once before the first pattern (task_display does it).
esp_err_t vibration_init(void);

// 'pulses' vibrations of on_ms, separated by off_ms. Replaces any pattern
// already running. Safe to call from any task (not from an ISR).
esp_err_t vibration_pattern(uint8_t pulses, uint32_t on_ms, uint32_t off_ms);

// Stops the motor and any pattern in progress.
void vibration_stop(void);
