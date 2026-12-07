#include "fall_alert.h"

#include <string.h>
#include <stdlib.h>
#include "app_config.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_random.h"
static const char *TAG = "VitaMove_Fall";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()      taskENTER_CRITICAL(&s_lock)
#define UNLOCK()    taskEXIT_CRITICAL(&s_lock)
#define LOGW(...)   ESP_LOGW(TAG, __VA_ARGS__)
static uint32_t random_u32(void) { return esp_random(); }
#else   // host unit tests
#define LOCK()
#define UNLOCK()
#define LOGW(...)
static uint32_t random_u32(void) { return ((uint32_t)rand() << 16) ^ (uint32_t)rand(); }
#endif

#define EVENT_QUEUE_LEN     8

static void (*s_urgent_cb)(void);

static struct {
    vm_fall_state_t st;
    uint32_t alert_id;
    int64_t  since_ms;
    int64_t  last_pulse_ms;
    int64_t  cooldown_until_ms;
    vm_fall_info_t info;
    uint8_t  help_reason;
    uint32_t help_seq;          // seq of the HELP event of the current alert
    bool     help_delivered;
} s;

static vm_fall_event_t s_events[EVENT_QUEUE_LEN];
static size_t   s_ev_head, s_ev_count;
static uint32_t s_ev_next_seq = 1;

// LOCK held. Never drops a HELP event to make room: the oldest other one goes.
static vm_fall_event_t *push_event_locked(uint8_t type, int64_t now_ms)
{
    if (s_ev_count == EVENT_QUEUE_LEN) {
        size_t victim = 0;
        for (size_t k = 0; k < s_ev_count; k++) {
            if (s_events[(s_ev_head + k) % EVENT_QUEUE_LEN].type != VM_FALL_EVT_HELP) { victim = k; break; }
        }
        for (size_t k = victim; k + 1 < s_ev_count; k++) {
            s_events[(s_ev_head + k) % EVENT_QUEUE_LEN] = s_events[(s_ev_head + k + 1) % EVENT_QUEUE_LEN];
        }
        s_ev_count--;
    }
    vm_fall_event_t *e = &s_events[(s_ev_head + s_ev_count) % EVENT_QUEUE_LEN];
    s_ev_count++;
    memset(e, 0, sizeof(*e));
    e->seq = s_ev_next_seq++;
    e->type = type;
    e->alert_id = s.alert_id;
    e->t_ms = now_ms;
    e->impact_g = s.info.impact_g;
    e->free_fall = s.info.free_fall;
    e->orient_change_deg = s.info.orient_change_deg;
    if (type != VM_FALL_EVT_DETECTED) e->delay_s = (uint32_t)((now_ms - s.since_ms) / 1000);
    return e;
}

// LOCK held: ASKING -> HELP_SENT
static void send_help_locked(uint8_t reason, int64_t now_ms)
{
    vm_fall_event_t *e = push_event_locked(VM_FALL_EVT_HELP, now_ms);
    e->reason = reason;
    s.help_seq = e->seq;
    s.help_reason = reason;
    s.help_delivered = false;
    s.st = VM_FALL_HELP_SENT;
    s.since_ms = now_ms;
}

void fall_alert_init(void (*urgent_cb)(void))
{
    s_urgent_cb = urgent_cb;
}

bool fall_alert_trigger(const vm_fall_info_t *info, int64_t now_ms)
{
    LOCK();
    if (s.st == VM_FALL_ASKING || now_ms < s.cooldown_until_ms) {
        UNLOCK();
        return false;
    }
    uint32_t id;
    do { id = random_u32(); } while (id == 0);
    s.alert_id = id;
    s.st = VM_FALL_ASKING;          // also replaces an old "help sent" notice
    s.since_ms = now_ms;
    s.last_pulse_ms = 0;
    s.help_delivered = false;
    if (info) s.info = *info; else memset(&s.info, 0, sizeof(s.info));
    push_event_locked(VM_FALL_EVT_DETECTED, now_ms);
    UNLOCK();
    LOGW("Posible caída (impacto %.1f g, caída libre %d, giro %.0f°): se pregunta al usuario.",
         info ? info->impact_g : 0.0f, info ? info->free_fall : 0, info ? info->orient_change_deg : 0.0f);
    return true;
}

uint32_t fall_alert_tick(int64_t now_ms)
{
    uint32_t ev = 0;
    bool urgent = false;
    LOCK();
    if (s.st == VM_FALL_ASKING) {
        if (now_ms - s.since_ms >= FALL_ASK_MS) {
            send_help_locked(VM_FALL_HELP_NO_RESPONSE, now_ms);
            ev |= VM_FALL_EV_HELP_SENT;
            urgent = true;
        } else if (s.last_pulse_ms == 0 || now_ms - s.last_pulse_ms >= FALL_ASK_VIBE_EVERY_MS) {
            s.last_pulse_ms = now_ms;
            ev |= VM_FALL_EV_ASK_PULSE;
        }
    }
    UNLOCK();
    if (urgent) {
        LOGW("Sin respuesta: se envía el aviso de ayuda.");
        if (s_urgent_cb) s_urgent_cb();
    }
    return ev;
}

void fall_alert_answer_ok(int64_t now_ms)
{
    LOCK();
    if (s.st == VM_FALL_ASKING) {
        push_event_locked(VM_FALL_EVT_CANCELLED, now_ms);
        s.st = VM_FALL_IDLE;
        s.cooldown_until_ms = now_ms + FALL_COOLDOWN_MS;
    }
    UNLOCK();
}

void fall_alert_request_help(int64_t now_ms)
{
    bool sent = false;
    LOCK();
    if (s.st == VM_FALL_ASKING) {
        send_help_locked(VM_FALL_HELP_USER, now_ms);
        sent = true;
    }
    UNLOCK();
    if (sent) {
        LOGW("El usuario pide ayuda: se envía el aviso.");
        if (s_urgent_cb) s_urgent_cb();
    }
}

void fall_alert_ack(void)
{
    LOCK();
    if (s.st == VM_FALL_HELP_SENT) {
        s.st = VM_FALL_IDLE;
        s.cooldown_until_ms = 0;
    }
    UNLOCK();
}

void fall_alert_get(vm_fall_status_t *out, int64_t now_ms)
{
    LOCK();
    out->state = (uint8_t)s.st;
    out->alert_id = s.alert_id;
    out->since_ms = s.since_ms;
    out->help_reason = s.help_reason;
    out->help_delivered = s.help_delivered;
    out->seconds_left = 0;
    if (s.st == VM_FALL_ASKING) {
        int64_t left = FALL_ASK_MS - (now_ms - s.since_ms);
        out->seconds_left = left > 0 ? (int)((left + 999) / 1000) : 0;
    }
    UNLOCK();
}

size_t fall_alert_peek_events(vm_fall_event_t *out, size_t max)
{
    LOCK();
    size_t n = s_ev_count < max ? s_ev_count : max;
    for (size_t i = 0; i < n; i++) out[i] = s_events[(s_ev_head + i) % EVENT_QUEUE_LEN];
    UNLOCK();
    return n;
}

void fall_alert_commit_events(uint32_t last_seq)
{
    LOCK();
    while (s_ev_count > 0 && (int32_t)(s_events[s_ev_head].seq - last_seq) <= 0) {
        if (s_events[s_ev_head].seq == s.help_seq) s.help_delivered = true;
        s_ev_head = (s_ev_head + 1) % EVENT_QUEUE_LEN;
        s_ev_count--;
    }
    UNLOCK();
}

size_t fall_alert_pending_events(void)
{
    LOCK();
    size_t n = s_ev_count;
    UNLOCK();
    return n;
}

const char *fall_alert_event_name(uint8_t type)
{
    switch (type) {
    case VM_FALL_EVT_DETECTED:  return "detected";
    case VM_FALL_EVT_CANCELLED: return "cancelled";
    case VM_FALL_EVT_HELP:      return "help_requested";
    default:                    return "unknown";
    }
}

const char *fall_alert_reason_name(uint8_t reason)
{
    return reason == VM_FALL_HELP_NO_RESPONSE ? "no_response" : "user";
}
