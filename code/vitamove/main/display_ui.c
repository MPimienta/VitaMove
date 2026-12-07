#include "display_ui.h"
#include "vm_fonts.h"

#include <stdio.h>
#include <string.h>

// ============================================================================
// LAYOUT AND COLOURS (240x240, GitHub-dark palette kept from the first design)
// ============================================================================
#define COL_BG              0x0D1117
#define COL_CARD_BG         0x161B22
#define COL_CARD_BORDER     0x30363D
#define COL_TEXT            0xF0F6FC
#define COL_TEXT_SOFT       0xC9D1D9    // date: brighter than the old grey, for contrast
#define COL_MUTED           0x8B949E
#define COL_BLUE            0x58A6FF
#define COL_GREEN           0x3FB950
#define COL_RED             0xF85149
#define COL_AMBER           0xFFA657
#define COL_ALARM_BG        0x3D1E20
#define COL_SETUP_BG        0x2D2410
#define COL_BUTTON          0xDA3633

#define CLOCK_Y             34      // top of the clock digits (font is "tight")
#define DATE_Y              98
#define CARD_W              220
#define CARD_H              92
#define CARD_PAD            10
#define BAR_SEGMENTS        4
#define BAR_SEG_W           45
#define BAR_SEG_GAP         6
#define BAR_SEG_H           10

// Pop-up: 220x220 = 84 % of the screen area
#define POPUP_SIZE          220
#define POPUP_PAD           10
#define POPUP_BUTTON_H      64      // ~7.5 mm on this panel: easy to hit

// Activity data older than this is shown as "no data" (sensor/task stopped)
#define ACT_STALE_MS        30000

#define WIFI_SETUP_URL_TEXT "192.168.4.1"     // same as WIFI_PORTAL_IP_STR

typedef enum { POPUP_NONE = 0, POPUP_REMINDER, POPUP_WIFI_SETUP } popup_mode_t;

typedef struct {
    lv_obj_t *lbl_wifi;
    lv_obj_t *lbl_gps;
    lv_obj_t *lbl_bat;
    lv_obj_t *lbl_debug;            // VM_POWER_DEBUG_SCREEN only
    lv_obj_t *lbl_time;
    lv_obj_t *lbl_date;
    lv_obj_t *card;
    lv_obj_t *lbl_act_title;
    lv_obj_t *lbl_act_value;
    lv_obj_t *bar[BAR_SEGMENTS];
    lv_obj_t *lbl_act_now;

    lv_obj_t     *popup;            // overlay on lv_layer_top(), NULL = none
    popup_mode_t  popup_mode;
    char          popup_key[96];    // content shown, to rebuild only on changes
} vm_ui_t;

static vm_ui_t s_ui;
static vm_ui_dismiss_cb_t s_on_dismiss;

static const char *const DIAS[]  = { "Domingo", "Lunes", "Martes", "Miércoles",
                                     "Jueves", "Viernes", "Sábado" };
static const char *const MESES[] = { "ene", "feb", "mar", "abr", "may", "jun",
                                     "jul", "ago", "sep", "oct", "nov", "dic" };
static const char *const NIVELES[] = { "En reposo", "Actividad ligera",
                                       "Actividad moderada", "Actividad intensa" };

// ----------------------------------------------------------------------------
// Update helpers: LVGL redraws (and sends over SPI) on every setter call, even
// with an identical value, so only touch what really changes.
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

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, txt);
    return l;
}

// ============================================================================
// POP-UP (reminder / WiFi setup): dimmed overlay + centred box
// ============================================================================
static void popup_close(void)
{
    if (s_ui.popup) {
        lv_obj_del(s_ui.popup);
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
    lv_obj_add_flag(ov, LV_OBJ_FLAG_CLICKABLE);         // taps don't reach the face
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

// Full-width, centred, wrapping label inside the pop-up box
static lv_obj_t *popup_label(lv_obj_t *box, const lv_font_t *font, uint32_t color, const char *txt)
{
    lv_obj_t *l = make_label(box, font, color, txt);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

static void dismiss_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
    if (s_ui.popup) lv_obj_add_flag(s_ui.popup, LV_OBJ_FLAG_HIDDEN);  // instant feedback
    if (s_on_dismiss) s_on_dismiss();
    // The pop-up is deleted by the next refresh, once the state says so
    // (never delete the object whose event is running).
}

static void popup_build_reminder(const vm_state_t *s)
{
    lv_obj_t *box = popup_open(COL_ALARM_BG, COL_RED, LV_FLEX_ALIGN_SPACE_BETWEEN);
    char buf[48];

    snprintf(buf, sizeof(buf), LV_SYMBOL_BELL " Recordatorio %02u:%02u",
             s->alarm_hour, s->alarm_min);
    popup_label(box, &vm_font_text_16, COL_AMBER, buf);

    lv_obj_t *body = popup_label(box, &vm_font_text_24, COL_TEXT, s->alarm_label);
    lv_obj_set_flex_grow(body, 1);              // takes the free space...
    lv_obj_set_style_pad_top(body, 18, 0);      // ...text sits in its upper-middle

    lv_obj_t *btn = lv_btn_create(box);
    lv_obj_set_size(btn, LV_PCT(100), POPUP_BUTTON_H);
    lv_obj_set_style_bg_color(btn, lv_color_hex(COL_BUTTON), 0);
    lv_obj_set_style_radius(btn, 10, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, dismiss_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl = make_label(btn, &vm_font_text_24, 0xFFFFFF, "ENTENDIDO");
    lv_obj_center(lbl);
}

static void popup_build_wifi_setup(const vm_state_t *s)
{
    lv_obj_t *box = popup_open(COL_SETUP_BG, COL_AMBER, LV_FLEX_ALIGN_SPACE_EVENLY);

    popup_label(box, &vm_font_text_16, COL_AMBER, LV_SYMBOL_WIFI " Configurar WiFi");
    popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, "Conecta el móvil a:");
    popup_label(box, &vm_font_text_24, COL_TEXT, s->wifi_setup_ssid);
    popup_label(box, &vm_font_text_16, COL_TEXT_SOFT, "Contraseña:");
    popup_label(box, &vm_font_text_24, COL_TEXT, s->wifi_setup_pass);
    popup_label(box, &vm_font_text_16, COL_AMBER, "Luego abre " WIFI_SETUP_URL_TEXT);
    // No button: it closes by itself when setup ends
}

// Priority: reminder > WiFi setup. Rebuilt only when the content changes.
static void popup_update(const vm_state_t *s)
{
    popup_mode_t mode = s->alarm_triggered   ? POPUP_REMINDER
                      : s->wifi_setup_active ? POPUP_WIFI_SETUP
                      : POPUP_NONE;
    char key[sizeof(s_ui.popup_key)];
    if (mode == POPUP_REMINDER) {
        snprintf(key, sizeof(key), "%02u%02u%s", s->alarm_hour, s->alarm_min, s->alarm_label);
    } else if (mode == POPUP_WIFI_SETUP) {
        snprintf(key, sizeof(key), "%s|%s", s->wifi_setup_ssid, s->wifi_setup_pass);
    } else {
        key[0] = '\0';
    }

    if (mode == s_ui.popup_mode && strcmp(key, s_ui.popup_key) == 0) return;

    popup_close();
    if (mode == POPUP_REMINDER)        popup_build_reminder(s);
    else if (mode == POPUP_WIFI_SETUP) popup_build_wifi_setup(s);
    s_ui.popup_mode = mode;
    strlcpy(s_ui.popup_key, key, sizeof(s_ui.popup_key));
}

bool vm_ui_popup_visible(void)
{
    return s_ui.popup != NULL;
}

// ============================================================================
// FACE
// ============================================================================
void vm_ui_create(lv_disp_t *disp, vm_ui_dismiss_cb_t on_dismiss)
{
    memset(&s_ui, 0, sizeof(s_ui));
    s_on_dismiss = on_dismiss;

    lv_obj_t *scr = lv_disp_get_scr_act(disp);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Top bar: WiFi | BLE/GPS | battery
    s_ui.lbl_wifi = make_label(scr, &vm_font_text_16, COL_MUTED, LV_SYMBOL_WIFI " --");
    lv_obj_align(s_ui.lbl_wifi, LV_ALIGN_TOP_LEFT, 8, 4);

    s_ui.lbl_gps = make_label(scr, &vm_font_text_16, COL_MUTED, LV_SYMBOL_BLUETOOTH " --");
    lv_obj_align(s_ui.lbl_gps, LV_ALIGN_TOP_MID, 0, 4);

    s_ui.lbl_bat = make_label(scr, &vm_font_text_16, COL_BLUE, LV_SYMBOL_BATTERY_EMPTY " --%");
    lv_obj_align(s_ui.lbl_bat, LV_ALIGN_TOP_RIGHT, -8, 4);

#if VM_POWER_DEBUG_SCREEN
    // Debug only: raw PMU values under the top bar (see app_state.h)
    s_ui.lbl_debug = make_label(scr, LV_FONT_DEFAULT, COL_MUTED, "");
    lv_obj_align(s_ui.lbl_debug, LV_ALIGN_TOP_MID, 0, 22);
#endif

    // Clock (no seconds: calmer for the user, one redraw per minute)
    s_ui.lbl_time = make_label(scr, &vm_font_clock_72, COL_TEXT, "--:--");
    lv_obj_align(s_ui.lbl_time, LV_ALIGN_TOP_MID, 0, CLOCK_Y);

    // Date: full weekday name (orientation), no year
    s_ui.lbl_date = make_label(scr, &vm_font_text_24, COL_TEXT_SOFT, "Esperando la hora");
    lv_obj_set_width(s_ui.lbl_date, 232);
    lv_label_set_long_mode(s_ui.lbl_date, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_ui.lbl_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ui.lbl_date, LV_ALIGN_TOP_MID, 0, DATE_Y);

    // Activity card: active time today, current level bar, level text
    s_ui.card = lv_obj_create(scr);
    lv_obj_set_size(s_ui.card, CARD_W, CARD_H);
    lv_obj_align(s_ui.card, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_set_style_bg_color(s_ui.card, lv_color_hex(COL_CARD_BG), 0);
    lv_obj_set_style_border_color(s_ui.card, lv_color_hex(COL_CARD_BORDER), 0);
    lv_obj_set_style_border_width(s_ui.card, 1, 0);
    lv_obj_set_style_radius(s_ui.card, 12, 0);
    lv_obj_set_style_pad_all(s_ui.card, CARD_PAD, 0);
    lv_obj_clear_flag(s_ui.card, LV_OBJ_FLAG_SCROLLABLE);

    s_ui.lbl_act_title = make_label(s_ui.card, &vm_font_text_16, COL_MUTED, "Activo hoy");
    lv_obj_align(s_ui.lbl_act_title, LV_ALIGN_TOP_LEFT, 0, 6);

    s_ui.lbl_act_value = make_label(s_ui.card, &vm_font_text_24, COL_GREEN, "0 min");
    lv_obj_align(s_ui.lbl_act_value, LV_ALIGN_TOP_RIGHT, 0, 0);

    for (int i = 0; i < BAR_SEGMENTS; i++) {
        lv_obj_t *seg = lv_obj_create(s_ui.card);
        lv_obj_remove_style_all(seg);
        lv_obj_set_size(seg, BAR_SEG_W, BAR_SEG_H);
        lv_obj_set_style_radius(seg, 3, 0);
        lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(seg, lv_color_hex(COL_CARD_BORDER), 0);
        lv_obj_align(seg, LV_ALIGN_TOP_LEFT, i * (BAR_SEG_W + BAR_SEG_GAP), 36);
        s_ui.bar[i] = seg;
    }

    s_ui.lbl_act_now = make_label(s_ui.card, &vm_font_text_16, COL_MUTED, "Midiendo actividad...");
    lv_obj_align(s_ui.lbl_act_now, LV_ALIGN_BOTTOM_LEFT, 0, 0);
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

    // GPS (comes from the phone over BLE)
    if (s->gps_valid) {
        set_text(s_ui.lbl_gps, LV_SYMBOL_GPS " OK");
        set_text_color(s_ui.lbl_gps, COL_GREEN);
    } else {
        set_text(s_ui.lbl_gps, LV_SYMBOL_BLUETOOTH " --");
        set_text_color(s_ui.lbl_gps, COL_MUTED);
    }

    // Battery: icon by level, "~" = estimated from voltage, charge symbol when charging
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
        snprintf(buf, sizeof(buf), LV_SYMBOL_USB " --%%");     // USB power, no battery reading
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
    set_text(s_ui.lbl_time, buf);   // re-centring is automatic (aligned to TOP_MID)

    int wday = (s->rtc_time.tm_wday >= 0 && s->rtc_time.tm_wday < 7) ? s->rtc_time.tm_wday : 0;
    int mon  = (s->rtc_time.tm_mon  >= 0 && s->rtc_time.tm_mon  < 12) ? s->rtc_time.tm_mon : 0;
    snprintf(buf, sizeof(buf), "%s, %d %s", DIAS[wday], s->rtc_time.tm_mday, MESES[mon]);
    set_text(s_ui.lbl_date, buf);
}

static void refresh_activity(const vm_activity_summary_t *a, int64_t now_ms)
{
    char buf[24];
    unsigned min = a->active_s_today / 60;
    if (min < 60) snprintf(buf, sizeof(buf), "%u min", min);
    else          snprintf(buf, sizeof(buf), "%uh %02um", min / 60, min % 60);  // fits beside the title
    set_text(s_ui.lbl_act_value, buf);

    bool have  = a->last_window_ms > 0;
    bool fresh = have && now_ms - a->last_window_ms <= ACT_STALE_MS;
    uint8_t level = a->last_level > 3 ? 3 : a->last_level;

    // Segments lit = level + 1 (resting shows one grey segment); all off without data
    int lit = fresh ? level + 1 : 0;
    uint32_t on_col = (level == 0) ? COL_MUTED : COL_GREEN;
    for (int i = 0; i < BAR_SEGMENTS; i++) {
        set_bg_color(s_ui.bar[i], i < lit ? on_col : COL_CARD_BORDER);
    }

    if (fresh) {
        set_text(s_ui.lbl_act_now, NIVELES[level]);
        set_text_color(s_ui.lbl_act_now, level == 0 ? COL_MUTED : COL_GREEN);
    } else {
        set_text(s_ui.lbl_act_now, have ? "Sin datos del sensor" : "Midiendo actividad...");
        set_text_color(s_ui.lbl_act_now, COL_MUTED);
    }
}

void vm_ui_refresh(const vm_state_t *s, const vm_activity_summary_t *act, int64_t now_ms)
{
    refresh_top_bar(s);
    refresh_clock(s);
    refresh_activity(act, now_ms);
    popup_update(s);
}
