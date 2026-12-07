#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// ACTIVITY CATALOG
// The activities the user can pick on the watch. Defined by a caregiver
// (family or clinic) and meant to be updated remotely: whoever receives a new
// list (e.g. telemetry, from ThingsBoard) only has to call
// activity_catalog_set_json(). The list is validated, saved in NVS (so it
// survives reboots and works offline) and shown on the next screen refresh.
//
// JSON format: an array of up to VM_ACTIVITY_MAX objects; only "id" and
// "name" are required:
//   [ { "id": "walk",              // a-z 0-9 _ -, up to 15 chars, unique
//       "name": "Caminar",         // shown on screen, up to 31 bytes (UTF-8)
//       "icon": "walk",            // see VM_ACTIVITY_ICON_NAMES, default "other"
//       "color": "#3FB950",        // optional, default green
//       "goal_min": 30,            // 0 = no goal
//       "max_min": 120,            // auto-stop after this; 0 = default 180
//       "idle_check_min": 10 },    // ask "¿Sigues?" after this long without
//     ... ]                        // movement; 0 = never (e.g. stretching)
//
// Rules: invalid items are skipped; an empty or invalid list falls back to the
// built-in defaults; "walk" (Caminar) is always present: if the list does not
// include it, the built-in one is added first.
// ============================================================================

#define VM_ACTIVITY_MAX         8
#define VM_ACTIVITY_ID_LEN      16
#define VM_ACTIVITY_NAME_LEN    32
#define VM_ACTIVITY_DEFAULT_MAX_MIN  180

typedef enum {
    VM_ICON_WALK = 0, VM_ICON_RUN, VM_ICON_BIKE, VM_ICON_SWIM, VM_ICON_GYM,
    VM_ICON_STRETCH, VM_ICON_HIKE, VM_ICON_GARDEN, VM_ICON_HEART, VM_ICON_RELAX,
    VM_ICON_CHAIR, VM_ICON_DANCE, VM_ICON_OTHER,
    VM_ICON_COUNT
} vm_activity_icon_t;

// Names accepted in the JSON "icon" field, in vm_activity_icon_t order
#define VM_ACTIVITY_ICON_NAMES { "walk", "run", "bike", "swim", "gym", "stretch", \
                                 "hike", "garden", "heart", "relax", "chair", "dance", "other" }

typedef struct {
    char     id[VM_ACTIVITY_ID_LEN];
    char     name[VM_ACTIVITY_NAME_LEN];
    uint8_t  icon;              // vm_activity_icon_t
    uint32_t color;             // 0xRRGGBB
    uint16_t goal_min;
    uint16_t max_min;
    uint16_t idle_check_min;
} vm_activity_def_t;

// Loads the saved list (or the defaults). Call once at boot, after NVS init.
void     activity_catalog_init(void);

// Copies the current list. Returns the number of activities.
size_t   activity_catalog_get(vm_activity_def_t *out, size_t max);

// Changes every time the list changes (the screen rebuilds its menu then)
uint32_t activity_catalog_version(void);

// Replaces the list with a new one (see format above), saves it and applies
// it. Returns the number of valid activities applied (defaults if 0 were
// valid), or -1 if the text is not a JSON array (nothing changes then).
int      activity_catalog_set_json(const char *json);

// Back to the built-in list (and forgets the saved one)
void     activity_catalog_reset_defaults(void);
