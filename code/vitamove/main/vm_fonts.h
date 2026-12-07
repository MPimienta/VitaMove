#pragma once

#include "lvgl.h"

// ============================================================================
// VitaMove fonts (Montserrat, generated with tools/gen_lvgl_font.py)
//  - vm_font_clock_72: Bold 72 px, only "0123456789:- " (the clock)
//  - vm_font_text_24:  Medium 24 px, ASCII + Spanish accents (date, pop-ups)
//  - vm_font_text_16:  Medium 16 px, ASCII + Spanish accents (top bar, labels)
//  - vm_font_icons_28: activity icons (Font Awesome 5 Free Solid, CC BY 4.0),
//                      see k_icon_glyph[] in display_ui.c
// The text fonts fall back to the built-in Montserrat of the same size (or
// LV_FONT_DEFAULT) for LV_SYMBOL_* icons.
// ============================================================================
LV_FONT_DECLARE(vm_font_clock_72);
LV_FONT_DECLARE(vm_font_text_24);
LV_FONT_DECLARE(vm_font_text_16);
LV_FONT_DECLARE(vm_font_icons_28);
