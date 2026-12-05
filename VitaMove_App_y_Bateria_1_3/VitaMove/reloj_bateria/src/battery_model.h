#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {
    bool started;
    uint8_t first_pct, last_pct;
    int64_t first_ms, last_ms;
} vm_battery_model_t;
/* Returns estimated minutes, or -1 while unavailable. Monotonic time. */
int vm_battery_estimate(vm_battery_model_t *m, int pct, bool discharging,
                        int64_t now_ms);
