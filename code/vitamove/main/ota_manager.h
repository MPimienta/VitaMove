#pragma once

#include <stdbool.h>

// Confirm new firmware (or revert to previous if healthy == false)
void ota_confirm_or_rollback(bool healthy);

// Periodic check for updates
void task_ota(void *pvParameters);
