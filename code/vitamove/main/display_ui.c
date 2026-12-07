#include "display_ui.h"
#include "vm_fonts.h"
#include "activity_catalog.h"
#include "activity_session.h"
#include "reminders.h"
#include "fall_alert.h"
#include "steps.h"

#include <stdio.h>
#include <string.h>

// ============================================================================
// LAYOUT AND COLOURS (240x240, GitHub-dark palette kept from the first design)
// ============================================================================
#define COL_BG              0x0D1117
#define COL_CARD_BG         0x161B22
#define COL_CARD_BORDER     0x30363D
#define COL_TEXT            0xF0F6FC
#define COL_TEXT_SOFT       0xC9D1D9
#define COL_MUTED           0x8B949E
#define COL_BLUE            0x58A6FF
#define COL_GREEN           0x3FB950
#define COL_RED             0xF85149
#define COL_AMBER           0xFFA657
#define COL_ALARM_BG        0x3D1E20
#define COL_SETUP_BG        0x2D2410
#define COL_INFO_BG         0x161B22
#define COL_BTN_RED         0xDA3633
#define COL_BTN_GREEN       0x238636
#define COL_BTN_GREY        0x30363D
#define BTN_H_FALL          56      // two stacked buttons in the fall pop-up

#define CLOCK_Y             34
#define DATE_Y              98
#define CARD_W              220
#define CARD_H              86
#define CARD_COL_W          96      // two columns: steps | active time
#define CARD_VALUE_Y        18
#define CARD_BAR_Y          54
#define BAR_SEGMENTS        4
#define BAR_SEG_W           45
#define BAR_SEG_GAP         6
#define BAR_SEG_H           10
#define STEPS_BAR_W         (BAR_SEGMENTS * BAR_SEG_W + (BAR_SEGMENTS - 1) * BAR_SEG_GAP)
#define ICON_WALK           "\xEF\x95\x94"   // U+F554, also the "walk" activity icon

#define POPUP_SIZE          220     // 84 % of the screen area
#define POPUP_PAD           10
#define BTN_H_BIG           64      // ~7.5 mm: easy to hit
#define BTN_H_PAIR          60
#define BTN_H_SMALL         40

#define ROW_H               56      // activity list rows
#define LIST_W              228
#define ACT_STALE_MS        30000

#define WIFI_SETUP_URL_TEXT "192.168.4.1"     // same as WIFI_PORTAL_IP_STR

// Activity icons (Font Awesome glyphs in vm_font_icons_28), vm_activity_icon_t order
static const char *const k_icon_glyph[VM_ICON_COUNT] = {
    "\xEF\x95\x94",  // walk     U+F554
    "\xEF\x9C\x8C",  // run      U+F70C
    "\xEF\x88\x86",  // bike     U+F206
    "\xEF\x97\x84",  // swim     U+F5C4
    "\xEF\x91\x8B",  // gym      U+F44B
    "\xEF\x86\xAE",  // stretch  U+F1AE
    "\xEF\x9B\xAC",  // hike     U+F6EC
    "\xEF\x93\x98",  // garden   U+F4D8
    "\xEF\x88\x9E",  // heart    U+F21E
    "\xEF\x96\xBB",  // relax    U+F5BB
    "\xEF\x9B\x80",  // chair    U+F6C0
    "\xEF\x80\x81",  // dance    U+F001
    "\xEF\x80\x85",  // other    U+F005
};

static const char *const DIAS[]  = { "Domingo", "Lunes", "Martes", "Miércoles",
                                     "Jueves", "Viernes", "Sábado" };
static const char *const MESES[] = { "ene", "feb", "mar", "abr", "may", "jun",
                                     "jul", "ago", "sep", "oct", "nov", "dic" };
static const char *const NIVELES[] = { "En reposo", "Actividad ligera",
                                       "Actividad moderada", "Actividad intensa" };

// Pop-ups, highest priority first
typedef enum {
    POPUP_NONE = 0,
    POPUP_FALL_ASK,         // "¿Te has caído?" + countdown
    POPUP_FALL_SENT,        // help notice sent / being sent
    POPUP_REMINDER,         // caregiver reminder
    POPUP_WIFI_SETUP,       // setup mode instructions (can be hidden)
    POPUP_IDLE_CHECK,       // "¿Sigues...?"
    POPUP_SESSION_ENDED,    // ended by itself (max time / no answer)
    POPUP_GOAL,             // goal reached
    POPUP_STEPS_GOAL,       // daily step goal reached
    POPUP_CONFIRM_STOP,
    POPUP_CONFIRM_START,
} popup_mode_t;

// Button actions (passed as event user_data)
typedef enum {
    ACT_REMINDER_OK = 1, ACT_WIFI_HIDE, ACT_START_YES, ACT_START_NO,
    ACT_STOP_YES, ACT_STOP_NO, ACT_IDLE_CONTINUE, ACT_IDLE_STOP, ACT_GOAL_OK, ACT_ENDED_OK,
    ACT_FALL_OK, ACT_FALL_HELP, ACT_FALL_SENT_OK, ACT_STEPS_GOAL_OK,
} ui_action_t;

typedef struct {
    // Pages
    lv_obj_t *tv, *tile_face, *tile_act;
    lv_obj_t *dot[2];

    // Face
    lv_obj_t *lbl_wifi, *lbl_gps, *lbl_bat, *lbl_debug;
    lv_obj_t *lbl_time, *lbl_date;
    lv_obj_t *card, *lbl_act_title, *lbl_act_value, *bar[BAR_SEGMENTS];
    lv_obj_t *lbl_steps_title, *lbl_steps_value, *steps_bar;

    // Activity page: picker
    lv_obj_t *pick, *list;
    uint32_t  list_version;
    vm_activity_def_t defs[VM_ACTIVITY_MAX];
    size_t    n_defs;

    // Activity page: running activity
    lv_obj_t *run, *run_icon, *run_name, *run_min, *run_min_unit, *run_goal_bar, *run_goal_txt;

    // Pop-up
    lv_obj_t     *popup;            // overlay on lv_layer_top(), NULL = none
    popup_mode_t  popup_mode;
    char          popup_key[96];

    // UI-only state
    bool              confirm_start;
    vm_activity_def_t confirm_def;  // copy: the list may change meanwhile
    bool              confirm_stop;
    bool              wifi_hidden;  // setup pop-up hidden until setup ends

    // Reminder on screen
    uint32_t          reminder_seq;
    int64_t           reminder_fired_ms;

    // Fall pop-ups
    lv_obj_t         *fall_count_lbl;   // countdown line, updated every refresh
    int64_t           fall_since_ms;

    // Last inputs, to redraw at once after a tap
    vm_state_t            last_state;
    vm_activity_summary_t last_act;
    int64_t               last_now_ms;
    bool                  have_last;
} vm_ui_t;

static vm_ui_t s_ui;

static void ui_redraw(void);

// ----------------------------------------------------------------------------
// Helpers: LVGL redraws (and sends over SPI) on every setter call, even with an
// identical value, so only touch what really changes.
// ----------------------------------------------------------------------------
static bool set_text(lv_obj_t *obj, const char *txt)
{
    const char *cur = lv_label_get_text(obj);
    if (cur && strcmp(cur, txt) == 0) return false;
    lv_label_set_text(obj, txt);
    return true;
}

static void set_text_color(lv_obj_t *obj, uint32_t hex)
{
    lv_color_t c = lv_color_hex(hex);
    if (lv_color_to32(lv_obj_get_style_text_color(obj, LV_PART_MAIN)) != lv_color_to32(c)) {
        lv_obj_set_style_text_color(obj, c, 0);
    }
}

static void set_bg_color(lv_obj_t *obj, uint32_t hex)
{
    lv_color_t c = lv_color_hex(hex);
    if (lv_color_to32(lv_obj_get_style_bg_color(obj, LV_PART_MAIN)) != lv_color_to32(c)) {
        lv_obj_set_style_bg_color(obj, c, 0);
    }
}

static void set_border_color(lv_obj_t *obj, uint32_t hex)
{
    lv_color_t c = lv_color_hex(hex);
    if (lv_color_to32(lv_obj_get_style_border_color(obj, LV_PART_MAIN)) != lv_color_to32(c)) {
        lv_obj_set_style_border_color(obj, c, 0);
    }
}

static void set_hidden(lv_obj_t *obj, bool hidden)
{
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) == hidden) return;
    if (hidden) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, txt);
    return l;
}

// Name label that always fits its box: 24 px on one line if it fits, otherwise
// 16 px on up to two lines (with "..." if still too long).
static void set_fitted_name(lv_obj_t *l, const char *txt, lv_coord_t width)
{
    lv_point_t sz;
    lv_txt_get_size(&sz, txt, &vm_font_text_24, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool big = sz.x <= width;
    const lv_font_t *f = big ? &vm_font_text_24 : &vm_font_text_16;
    int lines = 1;
    if (!big) {
        lv_txt_get_size(&sz, txt, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lines = sz.x <= width ? 1 : 2;
    }
    if (lv_obj_get_style_text_font(l, LV_PART_MAIN) != f) lv_obj_set_style_text_font(l, f, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, width, lines * f->line_height);
    set_text(l, txt);
}

static const char *icon_glyph(uint8_t icon)
{
    return k_icon_glyph[icon < VM_ICON_COUNT ? icon : VM_ICON_OTHER];
}

static void action_event_cb(lv_event_t *e);

static lv_obj_t *make_button(lv_obj_t *parent, const char *txt, const lv_font_t *font,
                             uint32_t color, lv_coord_t w, lv_coord_t h, ui_action_t action)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(color), 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, action_event_cb, LV_EVENT_CLICKED, (void *)(intptr_t)action);
    lv_obj_t *lbl = make_label(btn, font, 0xFFFFFF, txt);
    lv_obj_center(lbl);
    return btn;
}

static void fmt_duration(char *buf, size_t len, uint32_t seconds)
{
    unsigned min = seconds / 60;
    if (min < 60) snprintf(buf, len, "%u min", min);
    else          snprintf(buf, len, "%uh %02um", min / 60, min % 60);
}

// 12345 -> "12.345" (Spanish thousands separator)
static void fmt_steps(char *buf, size_t len, uint32_t n)
{
    if (n >= 1000000) snprintf(buf, len, "%u.%03u.%03u", (unsigned)(n / 1000000), (unsigned)(n / 1000 % 1000), (unsigned)(n % 1000));
    else if (n >= 1000) snprintf(buf, len, "%u.%03u", (unsigned)(n / 1000), (unsigned)(n % 1000));
    else snprintf(buf, len, "%u", (unsigned)n);
}

// ============================================================================
// POP-UP: dimmed overlay + centred box. Built from parts; rebuilt only when
// its content changes. Deleted asynchronously: it may be closed from one of
// its own buttons.
// ============================================================================
static void popup_close(void)
{
    if (s_ui.popup) {
        lv_obj_del_async(s_ui.popup);
        s_ui.popup = NULL;
    }
    s_ui.popup_mode = POPUP_NONE;
    s_ui.popup_key[0] = '\0';
}

static lv_obj_t *popup_open(uint32_t bg, uint32_t border, lv_flex_align_t main_place)
{
    lv_obj_t *ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(ov);
    lv_obj_set_size(ov, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_60, 0);
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);         // taps don't reach the page
    lv_obj_clear_flag(ov, LV_OBJ_FLAG_SCROLLABLE);
    s_ui.popup = ov;

    lv_obj_t *box = lv_obj_create(ov);
    lv_obj_set_size(box, POPUP_SIZE, POPUP_SIZE);
    lv_obj_center(box);
    lv_obj_set_style_bg_color(box, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(border), 0);
    lv_obj_set_style_border_width(box, 2, 0);
    lv_obj_set_style_radius(box, 14, 0);
    lv_obj_set_style_pad_all(box, POPUP_PAD, 0);
    lv_obj_set_style_pad_row(box, 2, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, main_place, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return box;
}

static lv_obj_t *popup_label(lv_obj_t *box, const lv_font_t *font, uint32_t color, const char *txt)
{
    lv_obj_t *l = make_label(box, font, color, txt);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

// Body that takes the free space, text in its upper-middle
static lv_obj_t *popup_body(lv_obj_t *box, const char *txt, lv_coord_t pad_top)
{
    lv_obj_t *l = popup_label(box, &vm_font_text_24, COL_TEXT, txt);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_pad_top(l, pad_top, 0);
    return l;
}

// "Sí" (left, coloured) / "No" (right, grey) side by side
static void popup_yes_no(lv_obj_t *box, uint32_t yes_color, ui_action_t yes, ui_action_t no)
{
    lv_obj_t *row = lv_obj_create(box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), BTN_H_PAIR);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    make_button(row, "Sí", &vm_font_text_24, yes_color, 92, BTN_H_PAIR, yes);
    make_button(row, "No", &vm_font_text_24, COL_BTN_GREY, 92, BTN_H_PAIR, no);
}

static void popup_icon(lv_obj_t *box, const vm_activity_def_t *d)
{
    popup_label(box, &vm_font_icons_28, d->color, icon_glyph(d->icon));
}

// Reminder text: 24 px if it fits in 2 lines, otherwise 16 px (up to 4 lines)
static void popup_body_fitted(lv_obj_t *box, const char *txt)
{
    const lv_coord_t w = POPUP_SIZE - 2 * POPUP_PAD - 4;
    lv_point_t sz;
    lv_txt_get_size(&sz, txt, &vm_font_text_24, 0, 0, w, LV_TEXT_FLAG_NONE);
    bool big = sz.y <= 2 * vm_font_text_24.line_height;
    lv_obj_t *l = popup_label(box, big ? &vm_font_text_24 : &vm_font_text_16, COL_TEXT, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_pad_top(l, big ? 10 : 4, 0);
}

static void build_reminder(const vm_reminder_active_t *r)
{
    lv_obj_t *box = popup_open(COL_ALARM_BG, COL_RED, LV_FLEX_ALIGN_START);
    char buf[48];
    snprintf(buf, sizeof(buf), LV_SYMBOL_BELL " Recordatorio %02u:%02u", r->hour, r->min);
    popup_label(box, &vm_font_text_16, COL_AMBER, buf);
    popup_body_fitted(box, r->text);
    if (r->pending) {
        snprintf(buf, sizeof(buf), r->pending == 1 ? "Hay 1 aviso más" : "Hay %u avisos más",
                 (unsigned)r->pending);
        popup_label(box, &vm_font_text_16, COL_AMBER, buf);
    }
    make_button(box, "ENTENDIDO", &vm_font_text_24, COL_BTN_RED, LV_PCT(100), BTN_H_BIG, ACT_REMINDER_OK);
}

static void fall_countdown_text(char *buf, size_t len, int seconds)
{
    snprintf(buf, len, "Se pedirá ayuda en %d s", seconds);
}

static void build_fall_ask(const vm_fall_status_t *f)
{
    lv_obj_t *box = popup_open(COL_ALARM_BG, COL_RED, LV_FLEX_ALIGN_SPACE_BETWEEN);
    char buf[48];
    popup_label(box, &vm_font_text_24, COL_TEXT, "¿Te has caído?");
    fall_countdown_text(buf, sizeof(buf), f->seconds_left);
    s_ui.fall_count_lbl = popup_label(box, &vm_font_text_16, COL_AMBER, buf);
    make_button(box, "Estoy bien", &vm_font_text_24, COL_BTN_GREEN, LV_PCT(100), BTN_H_FALL, ACT_FALL_OK);
    make_button(box, "Pedir ayuda", &vm_font_text_24, COL_BTN_RED, LV_PCT(100), BTN_H_FALL, ACT_FALL_HELP);
}

// 0 = delivered, 1 = sending, 2 = no connection
static int fall_sent_status(const vm_fall_status_t *f, const vm_state_t *s)
{
    if (f->help_delivered) return 0;
    return s->wifi_connected ? 1 : 2;
}

static void build_fall_sent(const vm_fall_status_t *f, const vm_state_t *s)
{
    int st = fall_sent_status(f, s);
    lv_obj_t *box = popup_open(COL_ALARM_BG, st == 0 ? COL_GREEN : COL_AMBER, LV_FLEX_ALIGN_START);
    popup_label(box, &vm_font_text_16, st == 0 ? COL_GREEN : COL_AMBER, LV_SYMBOL_BELL " Aviso de ayuda");
    const char *txt = st == 0 ? "Aviso enviado. Tu cuidador ya está avisado."
                    : st == 1 ? "Enviando el aviso de ayuda..."
                    :           "Sin conexión. El aviso se enviará en cuanto haya WiFi.";
    popup_body_fitted(box, txt);
    make_button(box, "Vale", &vm_font_text_24, COL_BTN_GREY, LV_PCT(100), BTN_H_PAIR, ACT_FALL_SENT_OK);
}

static void build_wifi_setup(const vm_state_t *s)
{
    lv_obj_t *box = popup_open(COL_SETUP_BG, COL_AMBER, LV_FLEX_ALIGN_SPACE_EVENLY);
    popup_label(box, &vm_font_text_16, COL_AMBER, LV_SYMBOL_WIFI " Conecta el móvil a:");
    popup_label(box, &vm_font_text_24, COL_TEXT, s->wifi_setup_ssid);
    popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, "Contraseña:");
    popup_label(box, &vm_font_text_24, COL_TEXT, s->wifi_setup_pass);
    popup_label(box, &vm_font_text_16, COL_AMBER, "Luego abre " WIFI_SETUP_URL_TEXT);
    // Hiding is needed: away from known WiFi (e.g. on a walk) setup mode can
    // stay open for a long time and would cover the watch
    make_button(box, "Ocultar", &vm_font_text_16, COL_BTN_GREY, 120, BTN_H_SMALL, ACT_WIFI_HIDE);
}

static void build_idle_check(const vm_session_info_t *ss)
{
    lv_obj_t *box = popup_open(COL_INFO_BG, COL_AMBER, LV_FLEX_ALIGN_START);
    popup_label(box, &vm_font_text_16, COL_AMBER, "¿Sigues con la actividad?");
    popup_icon(box, &ss->def);
    popup_body(box, ss->def.name, 2);
    popup_yes_no(box, COL_BTN_GREEN, ACT_IDLE_CONTINUE, ACT_IDLE_STOP);
}

static void build_session_ended(const vm_session_info_t *ss)
{
    lv_obj_t *box = popup_open(COL_INFO_BG, COL_BLUE, LV_FLEX_ALIGN_START);
    char buf[48];
    popup_label(box, &vm_font_text_16, COL_BLUE, "Actividad terminada");
    popup_body(box, ss->end_name, 8);
    if (ss->end_reason == VM_SESSION_END_NO_RESPONSE) {
        popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, "Sin movimiento ni respuesta");
    } else {
        fmt_duration(buf, sizeof(buf), ss->end_elapsed_s);
        char line[64];
        snprintf(line, sizeof(line), "Tiempo máximo: %s", buf);
        popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, line);
    }
    make_button(box, "Vale", &vm_font_text_24, COL_BTN_GREY, LV_PCT(100), BTN_H_PAIR, ACT_ENDED_OK);
}

static void build_goal(const vm_session_info_t *ss)
{
    lv_obj_t *box = popup_open(COL_INFO_BG, COL_GREEN, LV_FLEX_ALIGN_START);
    char buf[48];
    popup_label(box, &vm_font_text_16, COL_GREEN, "¡Objetivo cumplido!");
    popup_icon(box, &ss->def);
    popup_body(box, ss->def.name, 2);
    snprintf(buf, sizeof(buf), "%u min. ¡Muy bien!", (unsigned)ss->def.goal_min);
    popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, buf);
    make_button(box, "Vale", &vm_font_text_24, COL_BTN_GREEN, LV_PCT(100), BTN_H_PAIR, ACT_GOAL_OK);
}

static void build_steps_goal(const vm_steps_info_t *st)
{
    lv_obj_t *box = popup_open(COL_INFO_BG, COL_GREEN, LV_FLEX_ALIGN_START);
    char buf[32], line[48];
    popup_label(box, &vm_font_text_16, COL_GREEN, "¡Objetivo de pasos!");
    popup_label(box, &vm_font_icons_28, COL_GREEN, ICON_WALK);
    fmt_steps(buf, sizeof(buf), st->goal);
    snprintf(line, sizeof(line), "%s pasos", buf);
    popup_body(box, line, 8);
    popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, "¡Muy bien!");
    make_button(box, "Vale", &vm_font_text_24, COL_BTN_GREEN, LV_PCT(100), BTN_H_PAIR, ACT_STEPS_GOAL_OK);
}

static void build_confirm(const vm_activity_def_t *d, bool start)
{
    lv_obj_t *box = popup_open(COL_INFO_BG, start ? COL_GREEN : COL_RED, LV_FLEX_ALIGN_START);
    popup_label(box, &vm_font_text_16, start ? COL_GREEN : COL_RED,
                start ? "¿Empezar actividad?" : "¿Terminar la actividad?");
    popup_icon(box, d);
    popup_body(box, d->name, 2);
    if (start) popup_yes_no(box, COL_BTN_GREEN, ACT_START_YES, ACT_START_NO);
    else       popup_yes_no(box, COL_BTN_RED, ACT_STOP_YES, ACT_STOP_NO);
}

static void popup_update(const vm_state_t *s, const vm_session_info_t *ss, const vm_reminder_active_t *rem,
                         const vm_fall_status_t *fall, const vm_steps_info_t *st, bool steps_popup)
{
    if (!s->wifi_setup_active) s_ui.wifi_hidden = false;     // next setup shows again
    if (!ss->active) s_ui.confirm_stop = false;
    if (ss->active) s_ui.confirm_start = false;

    popup_mode_t mode = fall->state == VM_FALL_ASKING              ? POPUP_FALL_ASK
                      : fall->state == VM_FALL_HELP_SENT           ? POPUP_FALL_SENT
                      : rem->active                                ? POPUP_REMINDER
                      : (s->wifi_setup_active && !s_ui.wifi_hidden) ? POPUP_WIFI_SETUP
                      : (ss->active && ss->idle_prompt)            ? POPUP_IDLE_CHECK
                      : ss->end_notice                             ? POPUP_SESSION_ENDED
                      : (ss->active && ss->goal_notice)            ? POPUP_GOAL
                      : steps_popup                                ? POPUP_STEPS_GOAL
                      : s_ui.confirm_stop                          ? POPUP_CONFIRM_STOP
                      : s_ui.confirm_start                         ? POPUP_CONFIRM_START
                      : POPUP_NONE;

    char key[sizeof(s_ui.popup_key)];
    switch (mode) {
    case POPUP_FALL_ASK:      snprintf(key, sizeof(key), "F%08lx", (unsigned long)fall->alert_id); break;
    case POPUP_FALL_SENT:
        snprintf(key, sizeof(key), "H%08lx|%d", (unsigned long)fall->alert_id, fall_sent_status(fall, s)); break;
    case POPUP_REMINDER:
        snprintf(key, sizeof(key), "R%lu|%u", (unsigned long)rem->seq, (unsigned)rem->pending); break;
    case POPUP_WIFI_SETUP:
        snprintf(key, sizeof(key), "W%s|%s", s->wifi_setup_ssid, s->wifi_setup_pass); break;
    case POPUP_IDLE_CHECK:    snprintf(key, sizeof(key), "I%08lx", (unsigned long)ss->id); break;
    case POPUP_SESSION_ENDED: snprintf(key, sizeof(key), "E%s%u", ss->end_name, (unsigned)ss->end_reason); break;
    case POPUP_GOAL:          snprintf(key, sizeof(key), "G%08lx", (unsigned long)ss->id); break;
    case POPUP_STEPS_GOAL:    snprintf(key, sizeof(key), "P%lu", (unsigned long)st->goal); break;
    case POPUP_CONFIRM_STOP:  snprintf(key, sizeof(key), "S%08lx", (unsigned long)ss->id); break;
    case POPUP_CONFIRM_START: snprintf(key, sizeof(key), "C%s", s_ui.confirm_def.id); break;
    default:                  key[0] = '\0'; break;
    }
    s_ui.reminder_seq = rem->active ? rem->seq : 0;
    s_ui.reminder_fired_ms = rem->fired_ms;
    s_ui.fall_since_ms = fall->since_ms;
    if (mode == s_ui.popup_mode && strcmp(key, s_ui.popup_key) == 0) {
        if (mode == POPUP_FALL_ASK && s_ui.fall_count_lbl) {
            char buf[48];
            fall_countdown_text(buf, sizeof(buf), fall->seconds_left);
            set_text(s_ui.fall_count_lbl, buf);
        }
        return;
    }

    popup_close();
    s_ui.fall_count_lbl = NULL;
    switch (mode) {
    case POPUP_FALL_ASK:      build_fall_ask(fall); break;
    case POPUP_FALL_SENT:     build_fall_sent(fall, s); break;
    case POPUP_REMINDER:      build_reminder(rem); break;
    case POPUP_WIFI_SETUP:    build_wifi_setup(s); break;
    case POPUP_IDLE_CHECK:    build_idle_check(ss); break;
    case POPUP_SESSION_ENDED: build_session_ended(ss); break;
    case POPUP_GOAL:          build_goal(ss); break;
    case POPUP_STEPS_GOAL:    build_steps_goal(st); break;
    case POPUP_CONFIRM_STOP:  build_confirm(&ss->def, false); break;
    case POPUP_CONFIRM_START: build_confirm(&s_ui.confirm_def, true); break;
    default: break;
    }
    s_ui.popup_mode = mode;
    strlcpy(s_ui.popup_key, key, sizeof(s_ui.popup_key));
}

static void action_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    int64_t now = s_ui.last_now_ms;

    switch ((ui_action_t)(intptr_t)lv_event_get_user_data(e)) {
    case ACT_REMINDER_OK:   reminders_ack(s_ui.reminder_seq, now); break;
    case ACT_WIFI_HIDE:     s_ui.wifi_hidden = true; break;
    case ACT_START_YES:
        s_ui.confirm_start = false;
        activity_session_start(&s_ui.confirm_def, now);
        break;
    case ACT_START_NO:      s_ui.confirm_start = false; break;
    case ACT_STOP_YES:
        s_ui.confirm_stop = false;
        activity_session_stop(VM_SESSION_END_USER, now);
        break;
    case ACT_STOP_NO:       s_ui.confirm_stop = false; break;
    case ACT_IDLE_CONTINUE: activity_session_answer_idle(true, now); break;
    case ACT_IDLE_STOP:     activity_session_answer_idle(false, now); break;
    case ACT_GOAL_OK:       activity_session_ack_goal(); break;
    case ACT_ENDED_OK:      activity_session_ack_end(); break;
    case ACT_FALL_OK:       fall_alert_answer_ok(now); break;
    case ACT_FALL_HELP:     fall_alert_request_help(now); break;
    case ACT_FALL_SENT_OK:  fall_alert_ack(); break;
    case ACT_STEPS_GOAL_OK: steps_goal_popup_ack(); break;
    }
    if (s_ui.popup) lv_obj_add_flag(s_ui.popup, LV_OBJ_FLAG_HIDDEN);  // instant feedback
    ui_redraw();
}

// ============================================================================
// PAGE 2: ACTIVITIES
// ============================================================================
static void row_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    size_t i = (size_t)(intptr_t)lv_event_get_user_data(e);
    if (i >= s_ui.n_defs) return;
    s_ui.confirm_def = s_ui.defs[i];
    s_ui.confirm_start = true;
    ui_redraw();
}

static void stop_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    s_ui.confirm_stop = true;
    ui_redraw();
}

// (Re)builds the list when the catalog changes
static void list_rebuild_if_needed(void)
{
    uint32_t v = activity_catalog_version();
    if (v == s_ui.list_version) return;
    s_ui.list_version = v;
    s_ui.n_defs = activity_catalog_get(s_ui.defs, VM_ACTIVITY_MAX);

    lv_obj_clean(s_ui.list);
    for (size_t i = 0; i < s_ui.n_defs; i++) {
        const vm_activity_def_t *d = &s_ui.defs[i];
        lv_obj_t *row = lv_obj_create(s_ui.list);
        lv_obj_set_size(row, LV_PCT(100), ROW_H);
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD_BG), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(COL_CARD_BORDER), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(row, lv_color_hex(d->color), 0);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_hor(row, 6, 0);
        lv_obj_set_style_pad_ver(row, 0, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
        lv_obj_add_event_cb(row, row_event_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *ic = make_label(row, &vm_font_icons_28, d->color, icon_glyph(d->icon));
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t *nm = make_label(row, &vm_font_text_24, COL_TEXT, "");
        set_fitted_name(nm, d->name, LIST_W - 2 - 12 - 40);
        lv_obj_align(nm, LV_ALIGN_LEFT_MID, 40, 0);
    }
}

static void create_activity_page(lv_obj_t *tile)
{
    // Picker
    s_ui.pick = lv_obj_create(tile);
    lv_obj_remove_style_all(s_ui.pick);
    lv_obj_set_size(s_ui.pick, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(s_ui.pick, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(s_ui.pick, &vm_font_text_16, COL_TEXT_SOFT, "¿Qué vas a hacer?");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 6);

    s_ui.list = lv_obj_create(s_ui.pick);
    lv_obj_remove_style_all(s_ui.list);
    lv_obj_set_size(s_ui.list, LIST_W, 3 * ROW_H + 2 * 8);
    lv_obj_align(s_ui.list, LV_ALIGN_TOP_MID, 0, 32);
    lv_obj_set_flex_flow(s_ui.list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_ui.list, 8, 0);
    lv_obj_set_scroll_dir(s_ui.list, LV_DIR_VER);   // sideways swipes go to the pages
    lv_obj_set_scrollbar_mode(s_ui.list, LV_SCROLLBAR_MODE_ACTIVE);

    // Running activity
    s_ui.run = lv_obj_create(tile);
    lv_obj_remove_style_all(s_ui.run);
    lv_obj_set_size(s_ui.run, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(s_ui.run, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ui.run, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *hdr = lv_obj_create(s_ui.run);
    lv_obj_remove_style_all(hdr);
    lv_obj_set_size(hdr, 224, 42);              // room for a 2-line long name
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 4);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hdr, 8, 0);
    lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    s_ui.run_icon = make_label(hdr, &vm_font_icons_28, COL_GREEN, icon_glyph(VM_ICON_WALK));
    s_ui.run_name = make_label(hdr, &vm_font_text_24, COL_TEXT, "");

    // Elapsed minutes: big number + "min"
    lv_obj_t *el = lv_obj_create(s_ui.run);
    lv_obj_remove_style_all(el);
    lv_obj_set_size(el, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(el, LV_ALIGN_TOP_MID, 0, 48);
    lv_obj_set_flex_flow(el, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(el, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(el, 6, 0);
    lv_obj_clear_flag(el, LV_OBJ_FLAG_SCROLLABLE);
    s_ui.run_min = make_label(el, &vm_font_clock_72, COL_TEXT, "0");
    s_ui.run_min_unit = make_label(el, &vm_font_text_24, COL_TEXT_SOFT, "min");

    s_ui.run_goal_bar = lv_bar_create(s_ui.run);
    lv_obj_set_size(s_ui.run_goal_bar, 200, 12);
    lv_obj_align(s_ui.run_goal_bar, LV_ALIGN_TOP_MID, 0, 110);
    lv_obj_set_style_bg_color(s_ui.run_goal_bar, lv_color_hex(COL_CARD_BORDER), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ui.run_goal_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ui.run_goal_bar, lv_color_hex(COL_GREEN), LV_PART_INDICATOR);
    lv_bar_set_range(s_ui.run_goal_bar, 0, 1000);

    s_ui.run_goal_txt = make_label(s_ui.run, &vm_font_text_16, COL_MUTED, "");
    lv_obj_align(s_ui.run_goal_txt, LV_ALIGN_TOP_MID, 0, 128);

    lv_obj_t *stop = lv_btn_create(s_ui.run);
    lv_obj_set_size(stop, 212, BTN_H_BIG);
    lv_obj_align(stop, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_bg_color(stop, lv_color_hex(COL_BTN_RED), 0);
    lv_obj_set_style_radius(stop, 10, 0);
    lv_obj_set_style_shadow_width(stop, 0, 0);
    lv_obj_add_event_cb(stop, stop_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = make_label(stop, &vm_font_text_24, 0xFFFFFF, "TERMINAR");
    lv_obj_center(sl);
}

static void refresh_activity_page(const vm_session_info_t *ss, const vm_activity_summary_t *a, int64_t now_ms)
{
    list_rebuild_if_needed();
    set_hidden(s_ui.pick, ss->active);
    set_hidden(s_ui.run, !ss->active);
    if (!ss->active) return;

    char buf[48];
    const vm_activity_def_t *d = &ss->def;
    set_text(s_ui.run_icon, icon_glyph(d->icon));
    set_text_color(s_ui.run_icon, d->color);
    // Header: shrink-wrap short names (centred with the icon), cap long ones
    lv_point_t sz;
    lv_txt_get_size(&sz, d->name, &vm_font_text_24, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (sz.x <= 180) {
        if (lv_obj_get_style_text_font(s_ui.run_name, LV_PART_MAIN) != &vm_font_text_24)
            lv_obj_set_style_text_font(s_ui.run_name, &vm_font_text_24, 0);
        lv_label_set_long_mode(s_ui.run_name, LV_LABEL_LONG_WRAP);
        lv_obj_set_size(s_ui.run_name, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        set_text(s_ui.run_name, d->name);
    } else {
        set_fitted_name(s_ui.run_name, d->name, 180);
    }

    snprintf(buf, sizeof(buf), "%u", (unsigned)(ss->elapsed_s / 60));
    set_text(s_ui.run_min, buf);
    set_text_color(s_ui.run_min, d->color);

    if (d->goal_min) {
        set_hidden(s_ui.run_goal_bar, false);
        uint32_t permille = ss->elapsed_s * 1000u / ((uint32_t)d->goal_min * 60u);
        int32_t value = permille > 1000 ? 1000 : (int32_t)permille;
        if (lv_bar_get_value(s_ui.run_goal_bar) != value) lv_bar_set_value(s_ui.run_goal_bar, value, LV_ANIM_OFF);
        lv_color_t c = lv_color_hex(d->color);
        if (lv_color_to32(lv_obj_get_style_bg_color(s_ui.run_goal_bar, LV_PART_INDICATOR)) != lv_color_to32(c)) {
            lv_obj_set_style_bg_color(s_ui.run_goal_bar, c, LV_PART_INDICATOR);
        }
        if (ss->goal_reached) {
            set_text(s_ui.run_goal_txt, "¡Objetivo cumplido!");
            set_text_color(s_ui.run_goal_txt, COL_GREEN);
        } else {
            snprintf(buf, sizeof(buf), "Objetivo: %u min", (unsigned)d->goal_min);
            set_text(s_ui.run_goal_txt, buf);
            set_text_color(s_ui.run_goal_txt, COL_MUTED);
        }
    } else {
        // No goal: show the live movement level instead
        set_hidden(s_ui.run_goal_bar, true);
        bool fresh = a->last_window_ms > 0 && now_ms - a->last_window_ms <= ACT_STALE_MS;
        uint8_t level = a->last_level > 3 ? 3 : a->last_level;
        set_text(s_ui.run_goal_txt, fresh ? NIVELES[level] : "Midiendo actividad...");
        set_text_color(s_ui.run_goal_txt, (fresh && level > 0) ? COL_GREEN : COL_MUTED);
    }
}

// ============================================================================
// PAGE 1: FACE
// ============================================================================
static void card_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    lv_obj_set_tile(s_ui.tv, s_ui.tile_act, LV_ANIM_ON);
}

static void update_dots(void)
{
    bool on_act = lv_tileview_get_tile_act(s_ui.tv) == s_ui.tile_act;
    set_bg_color(s_ui.dot[0], on_act ? COL_CARD_BORDER : COL_TEXT);
    set_bg_color(s_ui.dot[1], on_act ? COL_TEXT : COL_CARD_BORDER);
}

static void tv_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) update_dots();
}

static void create_face(lv_obj_t *tile)
{
    // Top bar: WiFi | BLE/GPS | battery
    s_ui.lbl_wifi = make_label(tile, &vm_font_text_16, COL_MUTED, LV_SYMBOL_WIFI " --");
    lv_obj_align(s_ui.lbl_wifi, LV_ALIGN_TOP_LEFT, 8, 4);
    s_ui.lbl_gps = make_label(tile, &vm_font_text_16, COL_MUTED, LV_SYMBOL_BLUETOOTH " --");
    lv_obj_align(s_ui.lbl_gps, LV_ALIGN_TOP_MID, 0, 4);
    s_ui.lbl_bat = make_label(tile, &vm_font_text_16, COL_BLUE, LV_SYMBOL_BATTERY_EMPTY " --%");
    lv_obj_align(s_ui.lbl_bat, LV_ALIGN_TOP_RIGHT, -8, 4);

#if VM_POWER_DEBUG_SCREEN
    s_ui.lbl_debug = make_label(tile, LV_FONT_DEFAULT, COL_MUTED, "");
    lv_obj_align(s_ui.lbl_debug, LV_ALIGN_TOP_MID, 0, 22);
#endif

    // Clock (no seconds) and date (full weekday name, no year)
    s_ui.lbl_time = make_label(tile, &vm_font_clock_72, COL_TEXT, "--:--");
    lv_obj_align(s_ui.lbl_time, LV_ALIGN_TOP_MID, 0, CLOCK_Y);

    s_ui.lbl_date = make_label(tile, &vm_font_text_24, COL_TEXT_SOFT, "Esperando la hora");
    lv_obj_set_width(s_ui.lbl_date, 232);
    lv_label_set_long_mode(s_ui.lbl_date, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_ui.lbl_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ui.lbl_date, LV_ALIGN_TOP_MID, 0, DATE_Y);

    // Activity card (tap -> activity page)
    s_ui.card = lv_obj_create(tile);
    lv_obj_set_size(s_ui.card, CARD_W, CARD_H);
    lv_obj_align(s_ui.card, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_set_style_bg_color(s_ui.card, lv_color_hex(COL_CARD_BG), 0);
    lv_obj_set_style_bg_color(s_ui.card, lv_color_hex(COL_CARD_BORDER), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(s_ui.card, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_border_width(s_ui.card, 1, 0);
    lv_obj_set_style_radius(s_ui.card, 12, 0);
    lv_obj_set_style_pad_hor(s_ui.card, 10, 0);
    lv_obj_set_style_pad_ver(s_ui.card, 8, 0);
    lv_obj_clear_flag(s_ui.card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_ui.card, card_event_cb, LV_EVENT_CLICKED, NULL);

    // Left column: steps today
    s_ui.lbl_steps_title = make_label(s_ui.card, &vm_font_text_16, COL_MUTED, "Pasos");
    lv_obj_align(s_ui.lbl_steps_title, LV_ALIGN_TOP_LEFT, 0, 0);
    s_ui.lbl_steps_value = make_label(s_ui.card, &vm_font_text_24, COL_BLUE, "--");
    lv_obj_align(s_ui.lbl_steps_value, LV_ALIGN_TOP_LEFT, 0, CARD_VALUE_Y);

    // Right column: active time today, or the running activity
    s_ui.lbl_act_title = make_label(s_ui.card, &vm_font_text_16, COL_MUTED, "Activo");
    lv_label_set_long_mode(s_ui.lbl_act_title, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_ui.lbl_act_title, CARD_COL_W);
    lv_obj_set_style_text_align(s_ui.lbl_act_title, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(s_ui.lbl_act_title, LV_ALIGN_TOP_RIGHT, 0, 0);

    s_ui.lbl_act_value = make_label(s_ui.card, &vm_font_text_24, COL_GREEN, "0 min");
    lv_obj_align(s_ui.lbl_act_value, LV_ALIGN_TOP_RIGHT, 0, CARD_VALUE_Y);

    // Bottom: progress to the step goal, or (no goal) the live movement level
    s_ui.steps_bar = lv_bar_create(s_ui.card);
    lv_obj_set_size(s_ui.steps_bar, STEPS_BAR_W, BAR_SEG_H);
    lv_obj_align(s_ui.steps_bar, LV_ALIGN_TOP_LEFT, 0, CARD_BAR_Y);
    lv_bar_set_range(s_ui.steps_bar, 0, 1000);
    lv_obj_set_style_radius(s_ui.steps_bar, 3, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ui.steps_bar, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_ui.steps_bar, lv_color_hex(COL_CARD_BORDER), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ui.steps_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ui.steps_bar, lv_color_hex(COL_BLUE), LV_PART_INDICATOR);
    lv_obj_clear_flag(s_ui.steps_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_ui.steps_bar, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < BAR_SEGMENTS; i++) {
        lv_obj_t *seg = lv_obj_create(s_ui.card);
        lv_obj_remove_style_all(seg);
        lv_obj_set_size(seg, BAR_SEG_W, BAR_SEG_H);
        lv_obj_set_style_radius(seg, 3, 0);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(seg, lv_color_hex(COL_CARD_BORDER), 0);
        lv_obj_align(seg, LV_ALIGN_TOP_LEFT, i * (BAR_SEG_W + BAR_SEG_GAP), CARD_BAR_Y);
        lv_obj_clear_flag(seg, LV_OBJ_FLAG_CLICKABLE);
        s_ui.bar[i] = seg;
    }
}

static void refresh_top_bar(const vm_state_t *s)
{
    char buf[40];

    if (s->wifi_setup_active) {
        set_text(s_ui.lbl_wifi, LV_SYMBOL_SETTINGS " Config");
        set_text_color(s_ui.lbl_wifi, COL_AMBER);
    } else if (s->wifi_connected) {
        set_text(s_ui.lbl_wifi, LV_SYMBOL_WIFI " OK");
        set_text_color(s_ui.lbl_wifi, COL_GREEN);
    } else {
        set_text(s_ui.lbl_wifi, LV_SYMBOL_WIFI " --");
        set_text_color(s_ui.lbl_wifi, COL_RED);
    }

    if (s->gps_valid) {
        set_text(s_ui.lbl_gps, LV_SYMBOL_GPS " OK");
        set_text_color(s_ui.lbl_gps, COL_GREEN);
    } else {
        set_text(s_ui.lbl_gps, LV_SYMBOL_BLUETOOTH " --");
        set_text_color(s_ui.lbl_gps, COL_MUTED);
    }

    if (s->battery_valid) {
        uint8_t p = s->battery_pct;
        const char *icon = p > 80 ? LV_SYMBOL_BATTERY_FULL
                         : p > 55 ? LV_SYMBOL_BATTERY_3
                         : p > 30 ? LV_SYMBOL_BATTERY_2
                         : p > 10 ? LV_SYMBOL_BATTERY_1
                         :          LV_SYMBOL_BATTERY_EMPTY;
        snprintf(buf, sizeof(buf), "%s%s %s%u%%", s->charging ? LV_SYMBOL_CHARGE " " : "",
                 icon, s->battery_from_voltage ? "~" : "", p);
    } else if (s->usb_connected) {
        snprintf(buf, sizeof(buf), LV_SYMBOL_USB " --%%");
    } else {
        snprintf(buf, sizeof(buf), LV_SYMBOL_BATTERY_EMPTY " --%%");
    }
    set_text(s_ui.lbl_bat, buf);
    set_text_color(s_ui.lbl_bat,
        (s->battery_valid && s->battery_pct <= 20 && !s->charging) ? COL_RED : COL_BLUE);

#if VM_POWER_DEBUG_SCREEN
    set_text(s_ui.lbl_debug, s->power_debug);
#endif
}

static void refresh_clock(const vm_state_t *s)
{
    char buf[48];
    if (!s->time_valid) return;     // keeps "--:--" / "Esperando la hora"

    snprintf(buf, sizeof(buf), "%02d:%02d", s->rtc_time.tm_hour, s->rtc_time.tm_min);
    set_text(s_ui.lbl_time, buf);

    int wday = (s->rtc_time.tm_wday >= 0 && s->rtc_time.tm_wday < 7) ? s->rtc_time.tm_wday : 0;
    int mon  = (s->rtc_time.tm_mon  >= 0 && s->rtc_time.tm_mon  < 12) ? s->rtc_time.tm_mon : 0;
    snprintf(buf, sizeof(buf), "%s, %d %s", DIAS[wday], s->rtc_time.tm_mday, MESES[mon]);
    set_text(s_ui.lbl_date, buf);
}

static void refresh_card(const vm_activity_summary_t *a, const vm_session_info_t *ss,
                         const vm_steps_info_t *st, int64_t now_ms)
{
    char buf[24];

    // Steps (blue; green once the goal is reached)
    if (st->available || st->today > 0) {
        fmt_steps(buf, sizeof(buf), st->today);
        set_text(s_ui.lbl_steps_value, buf);
    } else {
        set_text(s_ui.lbl_steps_value, "--");
    }
    set_text_color(s_ui.lbl_steps_value, st->goal_reached ? COL_GREEN : COL_BLUE);

    if (ss->active) {
        // Running activity: its name and elapsed time, in its colour
        set_text(s_ui.lbl_act_title, ss->def.name);
        set_text_color(s_ui.lbl_act_title, ss->def.color);
        fmt_duration(buf, sizeof(buf), ss->elapsed_s);
        set_text(s_ui.lbl_act_value, buf);
        set_text_color(s_ui.lbl_act_value, ss->def.color);
        set_border_color(s_ui.card, ss->def.color);
    } else {
        set_text(s_ui.lbl_act_title, "Activo");
        set_text_color(s_ui.lbl_act_title, COL_MUTED);
        fmt_duration(buf, sizeof(buf), a->active_s_today);
        set_text(s_ui.lbl_act_value, buf);
        set_text_color(s_ui.lbl_act_value, COL_GREEN);
        set_border_color(s_ui.card, COL_CARD_BORDER);
    }

    // Bottom bar: step goal progress if there is a goal...
    bool goal_bar = st->goal > 0;
    set_hidden(s_ui.steps_bar, !goal_bar);
    for (int i = 0; i < BAR_SEGMENTS; i++) set_hidden(s_ui.bar[i], goal_bar);
    if (goal_bar) {
        uint32_t permille = st->today >= st->goal ? 1000 : (uint32_t)((uint64_t)st->today * 1000 / st->goal);
        if (lv_bar_get_value(s_ui.steps_bar) != (int32_t)permille) lv_bar_set_value(s_ui.steps_bar, permille, LV_ANIM_OFF);
        lv_color_t c = lv_color_hex(st->goal_reached ? COL_GREEN : COL_BLUE);
        if (lv_color_to32(lv_obj_get_style_bg_color(s_ui.steps_bar, LV_PART_INDICATOR)) != lv_color_to32(c)) {
            lv_obj_set_style_bg_color(s_ui.steps_bar, c, LV_PART_INDICATOR);
        }
        return;
    }

    // ...otherwise the live movement level: segments lit = level + 1
    // (resting shows one grey segment); all off without recent data
    bool fresh = a->last_window_ms > 0 && now_ms - a->last_window_ms <= ACT_STALE_MS;
    uint8_t level = a->last_level > 3 ? 3 : a->last_level;
    int lit = fresh ? level + 1 : 0;
    uint32_t on_col = (level == 0) ? COL_MUTED : COL_GREEN;
    for (int i = 0; i < BAR_SEGMENTS; i++) {
        set_bg_color(s_ui.bar[i], i < lit ? on_col : COL_CARD_BORDER);
    }
}

// ============================================================================
// PUBLIC
// ============================================================================
void vm_ui_create(lv_disp_t *disp)
{
    memset(&s_ui, 0, sizeof(s_ui));

    lv_obj_t *scr = lv_disp_get_scr_act(disp);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_ui.tv = lv_tileview_create(scr);
    lv_obj_set_size(s_ui.tv, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_ui.tv, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(s_ui.tv, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_ui.tv, tv_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    s_ui.tile_face = lv_tileview_add_tile(s_ui.tv, 0, 0, LV_DIR_RIGHT);
    s_ui.tile_act  = lv_tileview_add_tile(s_ui.tv, 1, 0, LV_DIR_LEFT);

    create_face(s_ui.tile_face);
    create_activity_page(s_ui.tile_act);

    // Page dots (on the screen, above both pages)
    for (int i = 0; i < 2; i++) {
        lv_obj_t *d = lv_obj_create(scr);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, 7, 7);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(i == 0 ? COL_TEXT : COL_CARD_BORDER), 0);
        lv_obj_align(d, LV_ALIGN_BOTTOM_MID, i == 0 ? -7 : 7, -4);
        lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
        s_ui.dot[i] = d;
    }
    s_ui.list_version = 0;          // forces the first list build
}

static void refresh_all(const vm_state_t *s, const vm_activity_summary_t *act, int64_t now_ms)
{
    vm_session_info_t ss;
    activity_session_get(&ss, now_ms);
    vm_reminder_active_t rem;
    reminders_get_active(&rem);
    vm_fall_status_t fall;
    fall_alert_get(&fall, now_ms);
    vm_steps_info_t st;
    steps_get(&st);

    refresh_top_bar(s);
    refresh_clock(s);
    refresh_card(act, &ss, &st, now_ms);
    refresh_activity_page(&ss, act, now_ms);
    update_dots();
    popup_update(s, &ss, &rem, &fall, &st, steps_goal_popup_pending());
}

void vm_ui_refresh(const vm_state_t *s, const vm_activity_summary_t *act, int64_t now_ms)
{
    s_ui.last_state = *s;
    s_ui.last_act = *act;
    s_ui.last_now_ms = now_ms;
    s_ui.have_last = true;
    refresh_all(s, act, now_ms);
}

// Redraw at once after a tap, with the last state (session data is re-read)
static void ui_redraw(void)
{
    if (s_ui.have_last) refresh_all(&s_ui.last_state, &s_ui.last_act, s_ui.last_now_ms);
}

bool vm_ui_keep_awake(void)
{
    if (!s_ui.popup) return false;
    switch (s_ui.popup_mode) {
    case POPUP_FALL_ASK:
        return true;
    case POPUP_FALL_SENT:
        return s_ui.last_now_ms - s_ui.fall_since_ms < VM_REMINDER_AWAKE_MS;
    case POPUP_REMINDER:
        // On for the first minutes (while it vibrates); after that the normal
        // timeout applies and the reminder is still there on the next wake-up
        return s_ui.last_now_ms - s_ui.reminder_fired_ms < VM_REMINDER_AWAKE_MS;
    case POPUP_WIFI_SETUP:
    case POPUP_IDLE_CHECK:
        return true;
    default:
        return false;
    }
}

bool vm_ui_alert_active(void)
{
    if (!s_ui.popup) return false;
    switch (s_ui.popup_mode) {
    case POPUP_FALL_ASK:
    case POPUP_FALL_SENT:
    case POPUP_REMINDER:
    case POPUP_IDLE_CHECK:
        return true;
    default:
        return false;
    }
}

void vm_ui_go_home(void)
{
    s_ui.confirm_start = s_ui.confirm_stop = false;
    if (lv_tileview_get_tile_act(s_ui.tv) != s_ui.tile_face) {
        lv_obj_set_tile(s_ui.tv, s_ui.tile_face, LV_ANIM_OFF);
    }
    ui_redraw();
}
