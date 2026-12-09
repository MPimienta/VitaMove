#pragma once

#include <stdbool.h>

// ============================================================================
// PROCESSOR POWER MANAGEMENT (ESP-IDF esp_pm)
//
// Needs in menuconfig (otherwise everything here does nothing and the watch
// works as before, always awake):
//   Component config > Power Management > Support for power management
//       (CONFIG_PM_ENABLE)
//   Component config > FreeRTOS > Kernel > configUSE_TICKLESS_IDLE
//       (CONFIG_FREERTOS_USE_TICKLESS_IDLE)
//
// With them, the CPU runs between VM_PM_MIN_MHZ and VM_PM_MAX_MHZ as needed
// and, when every task is waiting, sleeps (automatic light sleep) until the
// next timer, a WiFi beacon or the touch interrupt.
// ============================================================================

// Call once in app_main, before the tasks start
void vm_pm_init(void);

// Screen on: no light sleep and full APB clock (the backlight PWM and the
// LCD's SPI need them). Called by display.c on wake / sleep.
void vm_pm_screen_on(bool on);

// true if automatic light sleep is enabled (menuconfig + VM_PM_LIGHT_SLEEP)
bool vm_pm_light_sleep_enabled(void);
