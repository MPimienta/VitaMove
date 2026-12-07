#include "steps.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs.h"
static const char *TAG = "VitaMove_Steps";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()      taskENTER_CRITICAL(&s_lock)
#define UNLOCK()    taskEXIT_CRITICAL(&s_lock)
#define LOGI(...)   ESP_LOGI(TAG, __VA_ARGS__)
#define LOGW(...)   ESP_LOGW(TAG, __VA_ARGS__)
#else   // host unit tests
#include <stdio.h>
#define LOCK()
#define UNLOCK()
#define LOGI(...)   do { if (0) printf(__VA_ARGS__); } while (0)
#define LOGW(...)   do { if (0) printf(__VA_ARGS__); } while (0)
#endif

#define NVS_NAMESPACE       "steps"
#define NVS_KEY_STATE       "state"
#define SAVE_EVERY_MS       (5 * 60 * 1000)     // while steps keep coming
#define MAX_DELTA           20000               // more at once = counter glitch, ignored
#define DAY_QUEUE_LEN       7
#define STATE_VERSION       1

// What survives a restart
typedef struct {
    uint32_t version;
    uint32_t day;           // YYYYMMDD of "today" (0 = unknown)
    uint32_t today;
    uint32_t last_sensor;   // sensor counter when "today" was last updated
    uint32_t goal;
    uint32_t goal_day;      // day the goal pop-up was shown
} saved_t;

static struct {
    saved_t  v;
    bool     have_last;     // last_sensor is meaningful
    bool     available;
    uint32_t since_boot_undated;   // steps added while the date was unknown
    bool     date_seen;     // a valid date was seen since boot
    bool     popup;
    bool     dirty;
    int64_t  last_save_ms;
    vm_steps_day_t days[DAY_QUEUE_LEN];
    size_t   days_head, days_count;
    uint32_t days_next_seq;
} s;

// ---------------------------------------------------------------------------
// NVS
// ---------------------------------------------------------------------------
#ifdef ESP_PLATFORM
static bool nvs_load(saved_t *out)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = sizeof(*out);
    esp_err_t err = nvs_get_blob(h, NVS_KEY_STATE, out, &len);
    nvs_close(h);
    return err == ESP_OK && len == sizeof(*out) && out->version == STATE_VERSION;
}

static void nvs_save(const saved_t *v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, NVS_KEY_STATE, v, sizeof(*v)) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}
#else
// Host tests: a "flash" that survives steps_init()
static saved_t s_host_nvs;
static bool    s_host_nvs_ok;
static bool nvs_load(saved_t *out) { if (s_host_nvs_ok) *out = s_host_nvs; return s_host_nvs_ok; }
static void nvs_save(const saved_t *v) { s_host_nvs = *v; s_host_nvs_ok = true; }
#endif

// ---------------------------------------------------------------------------
// Internal (called with the lock held; NVS writes outside it)
// ---------------------------------------------------------------------------
static uint32_t day_key(const struct tm *t)
{
    return (uint32_t)(t->tm_year + 1900) * 10000u + (uint32_t)(t->tm_mon + 1) * 100u + (uint32_t)t->tm_mday;
}

static void push_day(uint32_t day, uint32_t steps, uint32_t goal, int64_t now_ms)
{
    if (day == 0) return;
    if (s.days_count == DAY_QUEUE_LEN) {            // full: drop the oldest
        s.days_head = (s.days_head + 1) % DAY_QUEUE_LEN;
        s.days_count--;
    }
    vm_steps_day_t *d = &s.days[(s.days_head + s.days_count) % DAY_QUEUE_LEN];
    d->seq = s.days_next_seq++;
    d->day = day;
    d->steps = steps;
    d->goal = goal;
    d->t_ms = now_ms;
    s.days_count++;
}

static void check_goal(void)
{
    if (s.v.goal > 0 && s.v.today >= s.v.goal && s.v.day != 0 && s.v.goal_day != s.v.day) {
        s.v.goal_day = s.v.day;
        s.popup = true;
        s.dirty = true;
    }
}

// ---------------------------------------------------------------------------
// Public
// ---------------------------------------------------------------------------
void steps_init(void)
{
    saved_t v;
    bool ok = nvs_load(&v);
    LOCK();
    memset(&s, 0, sizeof(s));
    s.days_next_seq = 1;
    s.v.version = STATE_VERSION;
    if (ok) {
        s.v = v;
        s.have_last = true;
    }
    UNLOCK();
    if (ok) LOGI("Pasos recuperados: %u (día %u), objetivo %u.", (unsigned)v.today,
                 (unsigned)v.day, (unsigned)v.goal);
}

void steps_update(bool ok, uint32_t sensor_count, const struct tm *local, int64_t now_ms)
{
    bool save = false;
    saved_t snapshot;
    uint32_t closed_day = 0, closed_steps = 0;

    LOCK();
    s.available = ok;
    if (ok) {
        // 1) Date: close the previous day if it changed
        uint32_t key = local ? day_key(local) : 0;
        if (key != 0) {
            if (!s.date_seen) {
                s.date_seen = true;
                if (s.v.day == 0) {
                    s.v.day = key;                      // first date ever
                } else if (key != s.v.day) {
                    // Restarted on another day: what was saved belongs to the
                    // old day; steps since boot (undated) to the new one
                    uint32_t old = s.v.today >= s.since_boot_undated ? s.v.today - s.since_boot_undated : 0;
                    closed_day = s.v.day; closed_steps = old;
                    push_day(s.v.day, old, s.v.goal, now_ms);
                    s.v.day = key;
                    s.v.today = s.since_boot_undated;
                }
                s.dirty = true;
            } else if (key != s.v.day) {
                closed_day = s.v.day; closed_steps = s.v.today;
                push_day(s.v.day, s.v.today, s.v.goal, now_ms);
                s.v.day = key;
                s.v.today = 0;
                s.dirty = true;
                save = true;
            }
        }

        // 2) Steps since the last reading. A smaller counter = the sensor
        //    restarted it: everything it shows is new.
        uint32_t delta = 0;
        if (s.have_last) {
            delta = sensor_count >= s.v.last_sensor ? sensor_count - s.v.last_sensor : sensor_count;
        } else {
            delta = sensor_count;       // first run ever: the counter started with us
        }
        if (delta > MAX_DELTA) {
            LOGW("Salto del contador ignorado (%u -> %u).", (unsigned)s.v.last_sensor, (unsigned)sensor_count);
            delta = 0;
        }
        s.v.last_sensor = sensor_count;
        if (!s.have_last) s.dirty = true;
        s.have_last = true;
        if (delta > 0) {
            s.v.today += delta;
            if (!s.date_seen) s.since_boot_undated += delta;
            s.dirty = true;
        }

        uint32_t before = s.v.goal_day;
        check_goal();
        if (s.v.goal_day != before) save = true;

        save = s.dirty && (save || now_ms - s.last_save_ms >= SAVE_EVERY_MS);
        if (save) {
            snapshot = s.v;
            s.dirty = false;
            s.last_save_ms = now_ms;
        }
    }
    UNLOCK();

    if (closed_day) LOGI("Día %u cerrado: %u pasos.", (unsigned)closed_day, (unsigned)closed_steps);
    if (save) nvs_save(&snapshot);
}

void steps_get(vm_steps_info_t *out)
{
    LOCK();
    out->available = s.available;
    out->today = s.v.today;
    out->goal = s.v.goal;
    out->goal_reached = s.v.goal > 0 && s.v.today >= s.v.goal;
    UNLOCK();
}

bool steps_set_goal(int64_t goal)
{
    if (goal < 0 || goal > VM_STEPS_GOAL_MAX) return false;
    saved_t snapshot;
    LOCK();
    bool changed = s.v.goal != (uint32_t)goal;
    s.v.goal = (uint32_t)goal;
    // A new goal already met today does not pop up (it was set, not walked)
    if (changed && s.v.goal > 0 && s.v.today >= s.v.goal) s.v.goal_day = s.v.day;
    if (changed && s.v.goal == 0) s.popup = false;
    snapshot = s.v;
    UNLOCK();
    if (changed) {
        nvs_save(&snapshot);
        LOGI("Objetivo de pasos: %u.", (unsigned)goal);
    }
    return true;
}

bool steps_goal_popup_pending(void)
{
    LOCK();
    bool p = s.popup;
    UNLOCK();
    return p;
}

void steps_goal_popup_ack(void)
{
    LOCK();
    s.popup = false;
    UNLOCK();
}

size_t steps_peek_days(vm_steps_day_t *out, size_t max)
{
    LOCK();
    size_t n = s.days_count < max ? s.days_count : max;
    for (size_t i = 0; i < n; i++) out[i] = s.days[(s.days_head + i) % DAY_QUEUE_LEN];
    UNLOCK();
    return n;
}

void steps_commit_days(uint32_t last_seq)
{
    LOCK();
    while (s.days_count > 0 && (int32_t)(s.days[s.days_head].seq - last_seq) <= 0) {
        s.days_head = (s.days_head + 1) % DAY_QUEUE_LEN;
        s.days_count--;
    }
    UNLOCK();
}

void steps_flush(int64_t now_ms)
{
    saved_t snapshot;
    LOCK();
    bool save = s.dirty;
    if (save) { snapshot = s.v; s.dirty = false; s.last_save_ms = now_ms; }
    UNLOCK();
    if (save) nvs_save(&snapshot);
}
