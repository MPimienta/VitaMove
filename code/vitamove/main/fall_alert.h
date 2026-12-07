#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "fall_detect.h"

// ============================================================================
// FALL ALERT: what happens after a fall is detected
//
//   fall detected -> pop-up "¿Te has caído?" with a countdown (FALL_ASK_MS)
//     "Estoy bien"  -> cancelled, nothing is sent but a "cancelled" record
//     "Pedir ayuda" -> help notice sent now                 (reason "user")
//     no answer     -> help notice sent at the end          (reason "no_response")
//   help notice    -> pop-up "Aviso de ayuda" showing whether it reached
//                     ThingsBoard ("Enviando..." / "Enviado") until "Vale".
//
// Events go to ThingsBoard through telemetry.c. The help notice is urgent:
// fall_alert_init() takes a callback that wakes the telemetry task at once.
// Thread-safe (accelerometer task triggers, UI answers, telemetry sends).
// ============================================================================

typedef enum {
    VM_FALL_IDLE = 0,
    VM_FALL_ASKING,             // "¿Te has caído?" + countdown
    VM_FALL_HELP_SENT,          // "Aviso de ayuda" notice
} vm_fall_state_t;

typedef enum { VM_FALL_HELP_USER = 0, VM_FALL_HELP_NO_RESPONSE } vm_fall_help_reason_t;

typedef struct {
    uint8_t  state;             // vm_fall_state_t
    uint32_t alert_id;
    int      seconds_left;      // ASKING: until the notice is sent automatically
    uint8_t  help_reason;       // HELP_SENT
    bool     help_delivered;    // HELP_SENT: ThingsBoard confirmed reception
    int64_t  since_ms;          // when the current state began
} vm_fall_status_t;

// Bits returned by fall_alert_tick(), for vibration / screen
#define VM_FALL_EV_ASK_PULSE    (1u << 0)   // time for another vibration burst
#define VM_FALL_EV_HELP_SENT    (1u << 1)   // the notice was just sent (any reason)

void     fall_alert_init(void (*urgent_cb)(void));

// Accelerometer task: a fall was confirmed. Returns true if the question was
// shown (false while one is already open or just after "Estoy bien").
bool     fall_alert_trigger(const vm_fall_info_t *info, int64_t now_ms);

uint32_t fall_alert_tick(int64_t now_ms);           // ~4 Hz (display task)

void     fall_alert_answer_ok(int64_t now_ms);      // "Estoy bien"
void     fall_alert_request_help(int64_t now_ms);   // "Pedir ayuda"
void     fall_alert_ack(void);                      // "Vale" on the sent notice

void     fall_alert_get(vm_fall_status_t *out, int64_t now_ms);

// ---- Events for telemetry ----
typedef enum { VM_FALL_EVT_DETECTED = 0, VM_FALL_EVT_CANCELLED, VM_FALL_EVT_HELP } vm_fall_evt_type_t;

typedef struct {
    uint32_t seq;
    uint8_t  type;              // vm_fall_evt_type_t
    uint8_t  reason;            // HELP: vm_fall_help_reason_t
    uint32_t alert_id;
    int64_t  t_ms;              // esp_timer ms
    uint32_t delay_s;           // CANCELLED/HELP: seconds since the question
    float    impact_g;
    bool     free_fall;
    float    orient_change_deg;
} vm_fall_event_t;

size_t      fall_alert_peek_events(vm_fall_event_t *out, size_t max);
void        fall_alert_commit_events(uint32_t last_seq);   // after ThingsBoard confirms
size_t      fall_alert_pending_events(void);
const char *fall_alert_event_name(uint8_t type);
const char *fall_alert_reason_name(uint8_t reason);
