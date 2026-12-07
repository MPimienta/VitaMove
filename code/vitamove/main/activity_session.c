#include "activity_session.h"

#include <string.h>
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
static const char *TAG = "VitaMove_Session";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK()      taskENTER_CRITICAL(&s_lock)
#define UNLOCK()    taskEXIT_CRITICAL(&s_lock)
#define LOGI(...)   ESP_LOGI(TAG, __VA_ARGS__)
static uint32_t random_u32(void) { return esp_random(); }
#else   // host unit tests
#define LOCK()
#define UNLOCK()
#define LOGI(...)
static uint32_t random_u32(void) { return ((uint32_t)rand() << 16) ^ (uint32_t)rand(); }
#endif

#define EVENT_QUEUE_LEN     16
#define ACT_FRESH_MS        30000       // activity window newer than this = sensor alive

#define NVS_NAMESPACE       "act_sess"
#define NVS_KEY_RUNNING     "running"

typedef struct {                        // saved while a session runs
    uint32_t id;
    char     activity_id[VM_ACTIVITY_ID_LEN];
    char     activity_name[VM_ACTIVITY_NAME_LEN];
} saved_session_t;

static struct {
    bool              active;
    vm_activity_def_t def;
    uint32_t          id;
    int64_t           start_ms;
    int64_t           last_move_ms;
    int64_t           idle_since_ms;
    bool              goal_reached, goal_notice, idle_prompt;
    bool              end_notice;
    vm_session_end_t  end_reason;
    char              end_name[VM_ACTIVITY_NAME_LEN];
    uint32_t          end_elapsed_s;
} s;

static vm_session_event_t s_events[EVENT_QUEUE_LEN];
static size_t   s_ev_head, s_ev_count;
static uint32_t s_ev_next_seq = 1;

// ---------------------------------------------------------------------------
// NVS: the running session, to close it after a reboot
// ---------------------------------------------------------------------------
#ifdef ESP_PLATFORM
static void nvs_save_running(const saved_session_t *r)  // NULL = erase
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    if (r) nvs_set_blob(h, NVS_KEY_RUNNING, r, sizeof(*r));
    else   nvs_erase_key(h, NVS_KEY_RUNNING);
    nvs_commit(h);
    nvs_close(h);
}

static bool nvs_load_running(saved_session_t *r)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = sizeof(*r);
    bool ok = nvs_get_blob(h, NVS_KEY_RUNNING, r, &len) == ESP_OK && len == sizeof(*r);
    nvs_close(h);
    return ok;
}
#else
static void nvs_save_running(const saved_session_t *r) { (void)r; }
static bool nvs_load_running(saved_session_t *r) { (void)r; return false; }
#endif

// ---------------------------------------------------------------------------
// Event queue (call with LOCK held)
// ---------------------------------------------------------------------------
static vm_session_event_t *push_event_locked(void)
{
    if (s_ev_count == EVENT_QUEUE_LEN) {          // full: drop the oldest
        s_ev_head = (s_ev_head + 1) % EVENT_QUEUE_LEN;
        s_ev_count--;
    }
    vm_session_event_t *e = &s_events[(s_ev_head + s_ev_count) % EVENT_QUEUE_LEN];
    s_ev_count++;
    memset(e, 0, sizeof(*e));
    e->seq = s_ev_next_seq++;
    return e;
}

// Ends the running session (LOCK held). Caller erases the NVS record afterwards.
static void end_locked(vm_session_end_t reason, int64_t now_ms)
{
    uint32_t elapsed = (uint32_t)((now_ms - s.start_ms) / 1000);

    vm_session_event_t *e = push_event_locked();
    e->type = VM_SESSION_EVT_STOP;
    e->reason = (uint8_t)reason;
    e->session_id = s.id;
    e->t_ms = now_ms;
    e->duration_s = elapsed;
    e->goal_reached = s.goal_reached;
    strcpy(e->activity_id, s.def.id);
    strcpy(e->activity_name, s.def.name);

    // Ended by itself: tell the user what happened
    s.end_notice = (reason == VM_SESSION_END_MAX_TIME || reason == VM_SESSION_END_NO_RESPONSE);
    s.end_reason = reason;
    s.end_elapsed_s = elapsed;
    strcpy(s.end_name, s.def.name);

    s.active = false;
    s.id = 0;
    s.goal_notice = s.idle_prompt = false;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void activity_session_init(void)
{
    saved_session_t r;
    if (!nvs_load_running(&r)) return;
    r.activity_id[VM_ACTIVITY_ID_LEN - 1] = '\0';
    r.activity_name[VM_ACTIVITY_NAME_LEN - 1] = '\0';

    LOCK();
    vm_session_event_t *e = push_event_locked();
    e->type = VM_SESSION_EVT_STOP;
    e->reason = VM_SESSION_END_REBOOT;
    e->session_id = r.id;
    e->t_ms = 0;                        // at boot (real end time unknown)
    strcpy(e->activity_id, r.activity_id);
    strcpy(e->activity_name, r.activity_name);
    UNLOCK();

    nvs_save_running(NULL);
    LOGI("Sesión '%s' interrumpida por un reinicio: cerrada.", r.activity_name);
}

bool activity_session_start(const vm_activity_def_t *def, int64_t now_ms)
{
    if (!def) return false;
    saved_session_t r = {0};

    LOCK();
    if (s.active) { UNLOCK(); return false; }     // one at a time
    uint32_t id;
    do { id = random_u32(); } while (id == 0);
    s.active = true;
    s.def = *def;
    s.id = id;
    s.start_ms = s.last_move_ms = now_ms;
    s.goal_reached = s.goal_notice = s.idle_prompt = false;
    s.end_notice = false;

    vm_session_event_t *e = push_event_locked();
    e->type = VM_SESSION_EVT_START;
    e->session_id = id;
    e->t_ms = now_ms;
    strcpy(e->activity_id, def->id);
    strcpy(e->activity_name, def->name);
    UNLOCK();

    r.id = id;
    strcpy(r.activity_id, def->id);
    strcpy(r.activity_name, def->name);
    nvs_save_running(&r);
    LOGI("Actividad iniciada: '%s' (sesión %08lx).", def->name, (unsigned long)id);
    return true;
}

void activity_session_stop(vm_session_end_t reason, int64_t now_ms)
{
    LOCK();
    if (!s.active) { UNLOCK(); return; }
    end_locked(reason, now_ms);
    UNLOCK();
    nvs_save_running(NULL);
    LOGI("Actividad terminada (%s).", activity_session_reason_name(reason));
}

void activity_session_get(vm_session_info_t *out, int64_t now_ms)
{
    if (!out) return;
    LOCK();
    out->active = s.active;
    out->def = s.def;
    out->id = s.id;
    out->elapsed_s = s.active ? (uint32_t)((now_ms - s.start_ms) / 1000) : 0;
    out->goal_reached = s.goal_reached;
    out->goal_notice = s.goal_notice;
    out->idle_prompt = s.idle_prompt;
    out->end_notice = s.end_notice;
    out->end_reason = s.end_reason;
    strcpy(out->end_name, s.end_name);
    out->end_elapsed_s = s.end_elapsed_s;
    UNLOCK();
}

uint32_t activity_session_current_id(void)
{
    LOCK();
    uint32_t id = s.active ? s.id : 0;
    UNLOCK();
    return id;
}

uint32_t activity_session_tick(int64_t now_ms, const vm_activity_summary_t *act)
{
    uint32_t ev = 0;
    bool ended = false;

    LOCK();
    if (!s.active) { UNLOCK(); return 0; }

    uint32_t elapsed_s = (uint32_t)((now_ms - s.start_ms) / 1000);

    if (s.def.goal_min && !s.goal_reached && elapsed_s >= (uint32_t)s.def.goal_min * 60u) {
        s.goal_reached = s.goal_notice = true;
        ev |= VM_SESSION_EV_GOAL;
    }

    // Movement = a recent activity window at level >= 1
    bool moving = act && act->last_window_ms > 0 &&
                  now_ms - act->last_window_ms <= ACT_FRESH_MS && act->last_level >= 1;
    if (moving) {
        s.last_move_ms = now_ms;
        s.idle_prompt = false;          // moving again: the question answers itself
    }

    if (s.def.idle_check_min && !s.idle_prompt &&
        now_ms - s.last_move_ms >= (int64_t)s.def.idle_check_min * 60000) {
        s.idle_prompt = true;
        s.idle_since_ms = now_ms;
        ev |= VM_SESSION_EV_IDLE_PROMPT;
    }

    if (s.idle_prompt && now_ms - s.idle_since_ms >= VM_SESSION_IDLE_ANSWER_MS) {
        end_locked(VM_SESSION_END_NO_RESPONSE, now_ms);
        ended = true;
    } else if (elapsed_s >= (uint32_t)s.def.max_min * 60u) {
        end_locked(VM_SESSION_END_MAX_TIME, now_ms);
        ended = true;
    }
    UNLOCK();

    if (ended) {
        nvs_save_running(NULL);
        ev |= VM_SESSION_EV_AUTO_STOP;
        LOGI("Actividad terminada automáticamente.");
    }
    return ev;
}

void activity_session_ack_goal(void)
{
    LOCK();
    s.goal_notice = false;
    UNLOCK();
}

void activity_session_ack_end(void)
{
    LOCK();
    s.end_notice = false;
    UNLOCK();
}

void activity_session_answer_idle(bool continue_activity, int64_t now_ms)
{
    if (!continue_activity) {
        activity_session_stop(VM_SESSION_END_USER, now_ms);
        return;
    }
    LOCK();
    s.idle_prompt = false;
    s.last_move_ms = now_ms;            // ask again only after another idle period
    UNLOCK();
}

size_t activity_session_peek_events(vm_session_event_t *out, size_t max)
{
    LOCK();
    size_t n = s_ev_count < max ? s_ev_count : max;
    for (size_t i = 0; i < n; i++) out[i] = s_events[(s_ev_head + i) % EVENT_QUEUE_LEN];
    UNLOCK();
    return n;
}

void activity_session_commit_events(uint32_t last_seq)
{
    LOCK();
    while (s_ev_count > 0 && (int32_t)(s_events[s_ev_head].seq - last_seq) <= 0) {
        s_ev_head = (s_ev_head + 1) % EVENT_QUEUE_LEN;
        s_ev_count--;
    }
    UNLOCK();
}

const char *activity_session_reason_name(uint8_t reason)
{
    switch (reason) {
    case VM_SESSION_END_USER:        return "user";
    case VM_SESSION_END_MAX_TIME:    return "max_time";
    case VM_SESSION_END_NO_RESPONSE: return "no_response";
    case VM_SESSION_END_REBOOT:      return "reboot";
    default:                         return "unknown";
    }
}
