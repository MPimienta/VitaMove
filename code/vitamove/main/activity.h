#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// ACTIVITY WINDOWS
// The accelerometer task feeds every sample here. Samples are summarised in
// fixed windows (ACTIVITY_WINDOW_MS) and the finished windows wait in a RAM
// buffer until telemetry sends them in batches, each one with its own
// timestamp. If there is no connection the windows keep piling up (up to
// ACTIVITY_BUFFER_WINDOWS; after that the oldest are dropped).
//
// A small daily summary (active time today, latest level) is kept apart from
// the buffer for the watch screen, so it does not depend on what was sent.
// ============================================================================

typedef struct {
    uint32_t seq;           // increasing id, used to remove what was sent
    int64_t  t_start_ms;    // esp_timer time (ms since boot) at window start
    uint16_t samples;       // readings in the window
    float    mag_mean_g;    // mean acceleration magnitude, g (≈1 when still)
    float    mag_sd_g;      // standard deviation of the magnitude, g (movement)
    float    mag_max_g;     // highest magnitude, g (impacts)
    float    enmo_mg;       // mean of max(0, |a| - 1 g), milli-g (activity)
    uint8_t  level;         // 0 sedentary, 1 light, 2 moderate, 3 vigorous
    uint32_t session_id;    // activity session running when it ended, 0 = none
} vm_activity_window_t;

// Daily summary for the screen
typedef struct {
    uint32_t active_s_today;    // time at level >= 1 since local midnight
                                // (since boot while the clock is not set; not
                                // kept across reboots)
    uint8_t  last_level;        // level of the latest finished window
    int64_t  last_window_ms;    // esp_timer ms when that window ended, 0 = none yet
} vm_activity_summary_t;

// Call once before the tasks start. Returns false if there is no memory.
bool     activity_init(void);

// Accelerometer task: one raw BMA423 reading (ACCEL_LSB_PER_G counts per g) and the
// esp_timer time of the reading in ms.
void     activity_add_sample(int16_t x, int16_t y, int16_t z, int64_t now_ms);

// Telemetry task: copies up to max of the oldest windows, without removing
// them. Returns how many were copied.
size_t   activity_peek(vm_activity_window_t *out, size_t max);

// Telemetry task: removes every window with seq <= last_seq (after a
// successful publish). Safe even if the buffer overflowed in between.
void     activity_commit(uint32_t last_seq);

size_t   activity_pending(void);   // windows waiting to be sent
uint32_t activity_dropped(void);   // windows lost because the buffer was full

// Display task: today's summary (any task may call it)
void     activity_get_summary(vm_activity_summary_t *out);
