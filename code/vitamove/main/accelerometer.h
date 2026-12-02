#pragma once

// Periodically read BMA423 and save the
// acceleration in global state (vm_state_set_accel)
void task_accelerometer(void *pvParameters);
