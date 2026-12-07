#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <time.h>

// ============================================================================
// REMINDERS (alarms set by the caregiver)
// A list of reminders, received remotely (ThingsBoard shared attribute
// "reminders", see telemetry.c) and saved in NVS so they keep working offline
// and after a reboot. When one is due, its text pops up on the watch until the
// user taps "ENTENDIDO"; several due at once are shown one after another.
//
// JSON format: an array of up to VM_REMINDER_MAX objects:
//   [ { "id":   "pastilla_manana",     // a-z 0-9 _ -, up to 15 chars, unique
//       "text": "Toma la pastilla",    // shown on screen, up to 99 bytes (UTF-8)
//       "time": "09:00",               // local time (Spain), 24 h
//       "days": "daily" },             // optional, see below (default "daily")
//     { "id": "medico", "text": "Cita con el médico a las 11",
//       "time": "09:30", "date": "2026-12-24" },   // "date" = one time only
//     ... ]
// "days": "daily" | "weekdays" | "weekend" | an array of day names
//         ["mon","wed","fri"] (also Spanish: "lun","mar","mie","jue","vie","sab","dom").
// An empty array [] removes every reminder.
//
// If the watch was off or had no time at the due moment, a reminder is still
// shown up to VM_REMINDER_CATCHUP_MIN minutes late (with its scheduled time).
//
// Dynamic alarms (future, e.g. "walking under 30 min by 19:00"): any rule can
// call reminders_fire_now() and the text pops up the same way.
// ============================================================================

#define VM_REMINDER_MAX             16
#define VM_REMINDER_ID_LEN          16
#define VM_REMINDER_TEXT_LEN        100
#define VM_REMINDER_CATCHUP_MIN     15
#define VM_REMINDER_MISSED_MS       (30 * 60 * 1000)    // no tap after this -> "missed" event
#define VM_REMINDER_AWAKE_MS        (5 * 60 * 1000)     // screen kept on (and vibrating) this long

typedef struct {
    char     id[VM_REMINDER_ID_LEN];
    char     text[VM_REMINDER_TEXT_LEN];
    uint8_t  hour, min;
    uint8_t  days;              // repeating: bit0 = Monday ... bit6 = Sunday
    uint16_t year;              // one time only when != 0
    uint8_t  month, day;
} vm_reminder_def_t;

// The reminder on screen (the oldest one not acknowledged yet)
typedef struct {
    bool     active;
    uint32_t seq;               // identifies this showing (pass to reminders_ack)
    char     id[VM_REMINDER_ID_LEN];
    char     text[VM_REMINDER_TEXT_LEN];
    uint8_t  hour, min;         // scheduled time (dynamic: when it fired)
    bool     dynamic;
    int64_t  fired_ms;          // esp_timer ms
    uint8_t  pending;           // more waiting after this one
} vm_reminder_active_t;

// Loads the saved list. Call once at boot, after NVS init.
void     reminders_init(void);

// Replaces the list (format above), saves it and applies it. Returns the
// number of valid reminders, or -1 if the text is not a JSON array.
int      reminders_set_json(const char *json);

size_t   reminders_get(vm_reminder_def_t *out, size_t max);
uint32_t reminders_version(void);

// Call often (every second is fine) with the system time (time(NULL)) and
// esp_timer ms. Does nothing while the clock is not set. Returns how many
// reminders became due (the caller wakes the screen).
int      reminders_tick(time_t now, int64_t now_ms);

// Shows a reminder right away (dynamic alarms). Safe from any task.
bool     reminders_fire_now(const char *id, const char *text, int64_t now_ms);

bool     reminders_get_active(vm_reminder_active_t *out);
void     reminders_ack(uint32_t seq, int64_t now_ms);   // "ENTENDIDO"

// ---- Events for telemetry ----
typedef enum { VM_REM_EVT_FIRED = 0, VM_REM_EVT_ACK, VM_REM_EVT_MISSED } vm_reminder_evt_type_t;

typedef struct {
    uint32_t seq;
    uint8_t  type;              // vm_reminder_evt_type_t
    bool     dynamic;
    int64_t  t_ms;              // esp_timer ms
    uint32_t delay_s;           // ack/missed: seconds since it appeared
    uint8_t  hour, min;         // scheduled time
    char     id[VM_REMINDER_ID_LEN];
    char     text[VM_REMINDER_TEXT_LEN];
} vm_reminder_event_t;

size_t      reminders_peek_events(vm_reminder_event_t *out, size_t max);
void        reminders_commit_events(uint32_t last_seq);
const char *reminders_event_name(uint8_t type);
