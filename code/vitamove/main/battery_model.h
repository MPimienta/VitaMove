#pragma once
#include <stdbool.h>
#include <stdint.h>

// ============================================================================
// BATTERY AUTONOMY ESTIMATOR
// Least-squares fit of the gauge percentage over a sliding window of
// one-minute samples. Old samples drop out of the window instead of the whole
// model being reset, so the estimate stays visible once it is available.
// ============================================================================

#define VM_BATT_SAMPLE_PERIOD_MS   60000LL           // one stored sample per minute
#define VM_BATT_MAX_SAMPLES        180               // sliding window: up to 3 h
#define VM_BATT_MIN_SPAN_MS        (15LL * 60000LL)  // need >= 15 min of data
#define VM_BATT_MIN_DROP_PCT       2                 // and >= 2 points of drop
#define VM_BATT_MAX_GAP_MS         (5LL * 60000LL)   // longer gap -> restart
#define VM_BATT_JITTER_PCT         1                 // +1 point is gauge noise
#define VM_BATT_MAX_ESTIMATE_MIN   10080             // > 7 days -> not plausible

typedef struct {
    int64_t  t_ms[VM_BATT_MAX_SAMPLES];
    uint8_t  pct[VM_BATT_MAX_SAMPLES];
    uint16_t head;          // next write position
    uint16_t count;         // stored samples
    int64_t  last_input_ms; // last call while discharging (gap detection)
} vm_battery_model_t;

void vm_battery_model_reset(vm_battery_model_t *m);

/* Feed one reading (any rate; samples are thinned to one per minute).
   Returns estimated minutes, or -1 while unavailable. Monotonic time. */
int vm_battery_estimate(vm_battery_model_t *m, int pct, bool discharging,
                        int64_t now_ms);
