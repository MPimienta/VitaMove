#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

esp_err_t pcf8563_init(void);
esp_err_t rtc_set_time(const struct tm *t);
esp_err_t rtc_get_time(struct tm *out_tm);

void vm_rtc_set_reminder(uint8_t hour, uint8_t min, const char *label);
void vm_rtc_clear_reminder(void);

void task_rtc(void *pvParameters);