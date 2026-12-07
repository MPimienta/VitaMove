#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "lvgl.h"
#include "app_state.h"
#include "activity.h"

// ============================================================================
// WATCH UI (pure LVGL: no hardware, no FreeRTOS calls)
// Two pages, swiped sideways (or tap the activity card to go to page 2):
//   1. Face: top bar (WiFi | BLE/GPS | battery), big clock, date, activity card
//   2. Activities: pick one (with confirmation) / the running one with
//      "Terminar" (with confirmation)
// Reminders, WiFi setup and activity notices are pop-ups over both pages.
// Kept apart from display.c so it can be rendered on a PC for checks.
// All functions must be called with the LVGL lock held.
// ============================================================================

void vm_ui_create(lv_disp_t *disp);

// Updates the UI from a state snapshot. now_ms = esp_timer ms. Reads the
// activity catalog, the session and the reminders itself. Only changed
// objects are touched.
void vm_ui_refresh(const vm_state_t *s, const vm_activity_summary_t *act, int64_t now_ms);

// True while a pop-up that must keep the screen on is shown (a new reminder,
// WiFi setup, "¿Sigues...?"). Notices and confirmations follow the normal timeout.
bool vm_ui_keep_awake(void);

// True while an alert that needs full brightness is shown (fall question or
// notice, reminder, "¿Sigues...?").
bool vm_ui_alert_active(void);

// Back to the face page, closing any open confirmation (call on screen sleep)
void vm_ui_go_home(void);
