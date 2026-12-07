#pragma once

#include <stdint.h>
#include "lvgl.h"
#include "app_state.h"
#include "activity.h"

// ============================================================================
// WATCH FACE (pure LVGL: no hardware, no FreeRTOS calls)
// Layout (240x240): top bar (WiFi | BLE/GPS | battery), big clock, date,
// activity card. Reminders and WiFi setup are shown in a pop-up over the
// face. Kept apart from display.c so it can be rendered on a PC for checks.
// All functions must be called with the LVGL lock held.
// ============================================================================

// Called when the user taps the reminder pop-up's button
typedef void (*vm_ui_dismiss_cb_t)(void);

void vm_ui_create(lv_disp_t *disp, vm_ui_dismiss_cb_t on_dismiss);

// Updates the face from a state snapshot. now_ms = esp_timer ms (used to
// tell whether the activity data is recent). Only changed objects are touched.
void vm_ui_refresh(const vm_state_t *s, const vm_activity_summary_t *act, int64_t now_ms);

// True while a pop-up (reminder or WiFi setup) is on screen
bool vm_ui_popup_visible(void);
