#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "activity_catalog.h"
#include "activity.h"

// ============================================================================
// ACTIVITY SESSION: the activity the user started from the watch (one at a time)
//
// - Start/stop from the screen (after a confirmation there).
// - Goal: a one-time "goal reached" notice when elapsed >= goal_min.
// - Auto-stop after max_min.
// - Idle check: if the activity has idle_check_min > 0 and there is no movement
//   for that long, the screen asks "¿Sigues...?"; with no answer within
//   VM_SESSION_IDLE_ANSWER_MS the session ends by itself.
// - Start/stop events wait in a small RAM queue until telemetry sends them, so
//   they are not lost without connection. A session cut by a reboot is closed
//   with reason "reboot" at the next boot (the running session is kept in NVS).
//
// All functions are safe to call from any task.
// ============================================================================

#define VM_SESSION_IDLE_ANSWER_MS   (2 * 60 * 1000)

typedef enum {
    VM_SESSION_END_USER = 0,        // "Terminar" on the watch
    VM_SESSION_END_MAX_TIME,        // max_min reached
    VM_SESSION_END_NO_RESPONSE,     // idle check not answered
    VM_SESSION_END_REBOOT,          // the watch restarted during the session
} vm_session_end_t;

typedef struct {
    bool              active;
    vm_activity_def_t def;          // copy taken at start (later list changes don't affect it)
    uint32_t          id;           // session id, also sent with the activity windows
    uint32_t          elapsed_s;
    bool              goal_reached;
    bool              goal_notice;      // show "goal reached" (until acknowledged)
    bool              idle_prompt;      // show "¿Sigues...?" (until answered)
    // Notice about a session that ended by itself (until acknowledged)
    bool              end_notice;
    vm_session_end_t  end_reason;
    char              end_name[VM_ACTIVITY_NAME_LEN];
    uint32_t          end_elapsed_s;
} vm_session_info_t;

// Bits returned by activity_session_tick(), for vibration
#define VM_SESSION_EV_GOAL          (1u << 0)
#define VM_SESSION_EV_IDLE_PROMPT   (1u << 1)
#define VM_SESSION_EV_AUTO_STOP     (1u << 2)

// Call once at boot, after NVS init (closes a session cut by a reboot)
void     activity_session_init(void);

bool     activity_session_start(const vm_activity_def_t *def, int64_t now_ms);
void     activity_session_stop(vm_session_end_t reason, int64_t now_ms);
void     activity_session_get(vm_session_info_t *out, int64_t now_ms);
uint32_t activity_session_current_id(void);     // 0 = none

// Call periodically (display task, ~4 Hz): goal, max time, idle check.
uint32_t activity_session_tick(int64_t now_ms, const vm_activity_summary_t *act);

void     activity_session_ack_goal(void);
void     activity_session_ack_end(void);
void     activity_session_answer_idle(bool continue_activity, int64_t now_ms);

// ---- Events for telemetry ----
typedef enum { VM_SESSION_EVT_START = 0, VM_SESSION_EVT_STOP } vm_session_evt_type_t;

typedef struct {
    uint32_t seq;
    uint8_t  type;                  // vm_session_evt_type_t
    uint8_t  reason;                // vm_session_end_t (stop only)
    uint32_t session_id;
    int64_t  t_ms;                  // esp_timer ms (like activity windows)
    uint32_t duration_s;            // stop only
    bool     goal_reached;          // stop only
    char     activity_id[VM_ACTIVITY_ID_LEN];
    char     activity_name[VM_ACTIVITY_NAME_LEN];
} vm_session_event_t;

size_t      activity_session_peek_events(vm_session_event_t *out, size_t max);
void        activity_session_commit_events(uint32_t last_seq);
const char *activity_session_reason_name(uint8_t reason);
