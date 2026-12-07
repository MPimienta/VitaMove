#include "activity.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app_config.h"
#include "activity_session.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
static const char *TAG = "VitaMove_Activity";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()    taskENTER_CRITICAL(&s_lock)
#define UNLOCK()  taskEXIT_CRITICAL(&s_lock)
#define LOGW(...) ESP_LOGW(TAG, __VA_ARGS__)
#else   // host unit tests
#define LOCK()
#define UNLOCK()
#define LOGW(...)
#endif

// ACCEL_LSB_PER_G comes from app_config.h (depends on ACCEL_RANGE_G)

// A window needs at least this share of the expected readings, otherwise it
// is discarded (task stalled, sensor failing...).
#define MIN_FILL_PCT      50

// Wall-clock times before this mean the clock is not set yet (2024-01-01)
#define MIN_VALID_EPOCH_S 1704067200

// ---------------------------------------------------------------------------
// Ring buffer (shared: producer = accelerometer task, consumer = telemetry)
// ---------------------------------------------------------------------------
static vm_activity_window_t *s_buf;
static size_t   s_head;        // index of the oldest window
static size_t   s_count;
static uint32_t s_next_seq = 1;
static uint32_t s_dropped;

// ---------------------------------------------------------------------------
// Daily summary for the screen (producer = accelerometer task, any reader)
// ---------------------------------------------------------------------------
static uint32_t s_active_s_today;
static uint8_t  s_last_level;
static int64_t  s_last_window_ms;
static int      s_day_key = -1;     // local year*1000 + day of year, -1 = unknown

// ---------------------------------------------------------------------------
// Current window (only touched by the accelerometer task, no lock needed)
// ---------------------------------------------------------------------------
static bool    s_open;
static int64_t s_t_start;
static int64_t s_t_last;
static uint32_t s_n;
static double  s_mean, s_m2;   // Welford for the magnitude
static double  s_enmo_sum;
static float   s_max;

bool activity_init(void)
{
    if (s_buf) return true;
    size_t bytes = ACTIVITY_BUFFER_WINDOWS * sizeof(vm_activity_window_t);
#ifdef ESP_PLATFORM
    // The T-Watch has PSRAM: use it if enabled, keep internal RAM for WiFi/BLE.
    s_buf = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf) s_buf = heap_caps_malloc(bytes, MALLOC_CAP_8BIT);
#else
    s_buf = malloc(bytes);
#endif
    return s_buf != NULL;
}

static uint8_t level_from_enmo(float enmo_mg)
{
    if (enmo_mg >= ACTIVITY_VIGOROUS_MG) return 3;
    if (enmo_mg >= ACTIVITY_MODERATE_MG) return 2;
    if (enmo_mg >= ACTIVITY_LIGHT_MG)    return 1;
    return 0;
}

// Local calendar day, or -1 while the clock is not set. Call outside LOCK().
static int local_day_key(void)
{
    time_t now = time(NULL);
    if (now < MIN_VALID_EPOCH_S) return -1;
    struct tm t;
    localtime_r(&now, &t);
    return t.tm_year * 1000 + t.tm_yday;
}

// Must be called with LOCK() held. A new day restarts the counter; while the
// day is unknown the count simply keeps going (it is adopted once known).
static void summary_roll_day(int key)
{
    if (key < 0) return;
    if (s_day_key >= 0 && key != s_day_key) s_active_s_today = 0;
    s_day_key = key;
}

static void summary_add(uint8_t level, int64_t end_ms)
{
    int key = local_day_key();
    LOCK();
    summary_roll_day(key);
    if (level >= 1) s_active_s_today += ACTIVITY_WINDOW_MS / 1000;
    s_last_level = level;
    s_last_window_ms = end_ms;
    UNLOCK();
}

void activity_get_summary(vm_activity_summary_t *out)
{
    if (!out) return;
    int key = local_day_key();
    LOCK();
    summary_roll_day(key);          // midnight passes even without new windows
    out->active_s_today = s_active_s_today;
    out->last_level     = s_last_level;
    out->last_window_ms = s_last_window_ms;
    UNLOCK();
}

static void push_window(const vm_activity_window_t *w)
{
    if (!s_buf) return;
    bool dropped = false;
    LOCK();
    vm_activity_window_t *slot;
    if (s_count == ACTIVITY_BUFFER_WINDOWS) {
        // Full: overwrite the oldest
        slot = &s_buf[s_head];
        s_head = (s_head + 1) % ACTIVITY_BUFFER_WINDOWS;
        s_dropped++;
        dropped = true;
    } else {
        slot = &s_buf[(s_head + s_count) % ACTIVITY_BUFFER_WINDOWS];
        s_count++;
    }
    *slot = *w;
    slot->seq = s_next_seq++;
    UNLOCK();
    if (dropped && (s_dropped % 60) == 1) {
        LOGW("Buffer de actividad lleno: se descartan las ventanas más antiguas (%u perdidas).",
             (unsigned)s_dropped);
    }
}

static void close_window(void)
{
    const uint32_t expected = ACTIVITY_WINDOW_MS / ACCEL_READ_PERIOD_MS;
    if (s_open && s_n > 0 && s_n * 100 >= expected * MIN_FILL_PCT) {
        vm_activity_window_t w = {0};
        w.t_start_ms = s_t_start;
        w.samples    = (uint16_t)(s_n > UINT16_MAX ? UINT16_MAX : s_n);
        w.mag_mean_g = (float)s_mean;
        w.mag_sd_g   = (float)(s_n > 1 ? sqrt(s_m2 / (double)(s_n - 1)) : 0.0);
        w.mag_max_g  = s_max;
        w.enmo_mg    = (float)(s_enmo_sum / (double)s_n * 1000.0);
        w.level      = level_from_enmo(w.enmo_mg);
        w.session_id = activity_session_current_id();
        push_window(&w);                // no-op without a buffer...
        summary_add(w.level, s_t_last); // ...but the screen summary still updates
    }
    s_open = false;
}

static void open_window(int64_t t_start)
{
    s_open = true;
    s_t_start = t_start;
    s_n = 0;
    s_mean = s_m2 = s_enmo_sum = 0.0;
    s_max = 0.0f;
}

void activity_add_sample(int16_t x, int16_t y, int16_t z, int64_t now_ms)
{
    if (s_open) {
        if (now_ms - s_t_last > 2 * ACTIVITY_WINDOW_MS || now_ms < s_t_last) {
            // Long gap (task stalled, sensor failing): this window is not
            // representative of the time it covers; start again from now.
            close_window();
        } else if (now_ms - s_t_start >= ACTIVITY_WINDOW_MS) {
            int64_t next = s_t_start + ACTIVITY_WINDOW_MS;
            close_window();
            // Keep windows back to back while the readings are regular
            open_window(now_ms - next < ACTIVITY_WINDOW_MS ? next : now_ms);
        }
    }
    if (!s_open) open_window(now_ms);

    float fx = x / ACCEL_LSB_PER_G, fy = y / ACCEL_LSB_PER_G, fz = z / ACCEL_LSB_PER_G;
    double mag = sqrt((double)fx * fx + (double)fy * fy + (double)fz * fz);

    s_n++;
    double d = mag - s_mean;
    s_mean += d / (double)s_n;
    s_m2   += d * (mag - s_mean);
    s_enmo_sum += (mag > 1.0) ? (mag - 1.0) : 0.0;
    if ((float)mag > s_max) s_max = (float)mag;
    s_t_last = now_ms;
}

size_t activity_peek(vm_activity_window_t *out, size_t max)
{
    if (!s_buf || !out) return 0;
    LOCK();
    size_t n = s_count < max ? s_count : max;
    for (size_t i = 0; i < n; i++) {
        out[i] = s_buf[(s_head + i) % ACTIVITY_BUFFER_WINDOWS];
    }
    UNLOCK();
    return n;
}

void activity_commit(uint32_t last_seq)
{
    if (!s_buf) return;
    LOCK();
    // seq only grows, so the oldest windows are the ones to remove.
    // (int32_t) cast keeps it correct if seq ever wraps around.
    while (s_count > 0 && (int32_t)(s_buf[s_head].seq - last_seq) <= 0) {
        s_head = (s_head + 1) % ACTIVITY_BUFFER_WINDOWS;
        s_count--;
    }
    UNLOCK();
}

size_t activity_pending(void)
{
    LOCK();
    size_t n = s_count;
    UNLOCK();
    return n;
}

uint32_t activity_dropped(void)
{
    LOCK();
    uint32_t d = s_dropped;
    UNLOCK();
    return d;
}
