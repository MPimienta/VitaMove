#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

// PCF8563 real-time clock: keeps the time while the watch is off and sets the
// system clock at boot. Reminders are scheduled in reminders.c from the
// system clock.
esp_err_t pcf8563_init(void);
esp_err_t rtc_set_time(const struct tm *t);
esp_err_t rtc_get_time(struct tm *out_tm);

void task_rtc(void *pvParameters);
