#include "display.h"
#include "display_ui.h"
#include "board_config.h"
#include "app_config.h"
#include "app_state.h"
#include "activity.h"
#include "activity_session.h"
#include "hw_init.h"
#include "reminders.h"
#include "fall_alert.h"
#include "steps.h"
#include "vibration.h"

#include <stdio.h>
#include <stdbool.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_ft5x06.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

static const char *TAG = "VitaMove_Display";

// ----------------------------------------------------------------------------
// Orientation (can be overridden in board_config.h)
// On the T-Watch 2020 V3 the FT6336 reports coordinates rotated 180° relative
// to the ST7789 image (top-right touch arrived as bottom-left), so both touch
// axes are mirrored. That also fixes swipes: with X reversed, a swipe towards
// the activity page was read as a swipe in a direction with no page, and
// LVGL treated it as a plain tap.
//
// VM_DISPLAY_ROTATE_180: set to 1 only if the IMAGE itself is upside down
// (text upside down). The touch follows automatically.
// VM_TOUCH_DEBUG: 1 = log every press (x, y) to check the calibration.
// ----------------------------------------------------------------------------
#ifndef VM_DISPLAY_ROTATE_180
#define VM_DISPLAY_ROTATE_180   0
#endif
#ifndef VM_TOUCH_MIRROR_X
#define VM_TOUCH_MIRROR_X       1
#endif
#ifndef VM_TOUCH_MIRROR_Y
#define VM_TOUCH_MIRROR_Y       1
#endif
#ifndef VM_TOUCH_SWAP_XY
#define VM_TOUCH_SWAP_XY        0
#endif
#ifndef VM_TOUCH_DEBUG
#define VM_TOUCH_DEBUG          0
#endif

// Reminder vibration: 3 pulses when it appears, repeated every 30 s for
// VM_REMINDER_AWAKE_MS (the pop-up itself stays until dismissed).
#define ALARM_VIBE_PULSES       3
#define ALARM_VIBE_ON_MS        400
#define ALARM_VIBE_OFF_MS       250
#define ALARM_VIBE_REPEAT_MS    30000

// Activity session notices
#define GOAL_VIBE_PULSES        2       // goal reached
#define GOAL_VIBE_ON_MS         300
#define GOAL_VIBE_OFF_MS        200
#define IDLE_VIBE_PULSES        3       // "¿Sigues...?"
#define IDLE_VIBE_ON_MS         400
#define IDLE_VIBE_OFF_MS        250
#define AUTOSTOP_VIBE_ON_MS     800     // ended by itself: one long pulse

// Fall alert: strong bursts while asking (every FALL_ASK_VIBE_EVERY_MS), and a
// different pattern when the help notice goes out
#define FALL_VIBE_PULSES        4
#define FALL_VIBE_ON_MS         500
#define FALL_VIBE_OFF_MS        200
#define FALL_SENT_VIBE_PULSES   2
#define FALL_SENT_VIBE_ON_MS    900
#define FALL_SENT_VIBE_OFF_MS   300

static esp_lcd_panel_handle_t s_lcd_panel = NULL;
static bool s_display_awake = false;

// Must be called with the LVGL port lock held: the panel on/off command uses the
// same SPI device as LVGL's flush, and SPI transactions on one device are not
// safe from two tasks at once.
static void display_set_power(bool on)
{
    if (s_display_awake == on) return;
    s_display_awake = on;

    if (on) {
        if (s_lcd_panel) esp_lcd_panel_disp_on_off(s_lcd_panel, true);
        gpio_set_level(TFT_BL, 1);
        ESP_LOGI(TAG, "Pantalla encendida.");
    } else {
        gpio_set_level(TFT_BL, 0);
        if (s_lcd_panel) esp_lcd_panel_disp_on_off(s_lcd_panel, false);
        ESP_LOGI(TAG, "Pantalla en suspensión (toque para despertar).");
    }
}

// Called every loop: checks the reminder schedule, then starts, repeats and
// stops the vibration of the reminder on screen (each new one starts again).
// Returns true if a reminder just became due (wake the screen).
static bool reminders_update(void)
{
    static uint32_t shown_seq = 0;
    static int64_t  last_vibe_ms = 0;
    int64_t now = esp_timer_get_time() / 1000;

    bool due = reminders_tick(time(NULL), now) > 0;

    vm_reminder_active_t r;
    if (reminders_get_active(&r)) {
        if (r.seq != shown_seq) {               // a new one on screen
            shown_seq = r.seq;
            last_vibe_ms = now - ALARM_VIBE_REPEAT_MS;
            due = true;
        }
        if (now - last_vibe_ms >= ALARM_VIBE_REPEAT_MS && now - r.fired_ms <= VM_REMINDER_AWAKE_MS) {
            vibration_pattern(ALARM_VIBE_PULSES, ALARM_VIBE_ON_MS, ALARM_VIBE_OFF_MS);
            last_vibe_ms = now;
        }
    } else if (shown_seq) {
        shown_seq = 0;
        vibration_stop();                       // acknowledged
    }
    return due;
}

// Fall alert countdown and vibration. Returns true if the screen should wake.
static bool fall_update(void)
{
    static uint8_t last_state = VM_FALL_IDLE;
    int64_t now = esp_timer_get_time() / 1000;
    uint32_t ev = fall_alert_tick(now);

    if (ev & VM_FALL_EV_HELP_SENT) {
        vibration_pattern(FALL_SENT_VIBE_PULSES, FALL_SENT_VIBE_ON_MS, FALL_SENT_VIBE_OFF_MS);
    } else if (ev & VM_FALL_EV_ASK_PULSE) {
        vibration_pattern(FALL_VIBE_PULSES, FALL_VIBE_ON_MS, FALL_VIBE_OFF_MS);
    }

    vm_fall_status_t f;
    fall_alert_get(&f, now);
    bool changed = f.state != last_state;
    if (changed && last_state == VM_FALL_ASKING && f.state == VM_FALL_IDLE) {
        vibration_stop();                       // "Estoy bien"
    }
    last_state = f.state;
    return ev != 0 || (changed && f.state != VM_FALL_IDLE);
}

// Session goal / idle check / max time. Runs every loop, screen on or off.
// Returns true if the screen should wake to show a notice.
static bool session_update(void)
{
    vm_activity_summary_t act;
    activity_get_summary(&act);
    uint32_t ev = activity_session_tick(esp_timer_get_time() / 1000, &act);

    if (ev & VM_SESSION_EV_IDLE_PROMPT) {
        vibration_pattern(IDLE_VIBE_PULSES, IDLE_VIBE_ON_MS, IDLE_VIBE_OFF_MS);
    } else if (ev & VM_SESSION_EV_AUTO_STOP) {
        vibration_pattern(1, AUTOSTOP_VIBE_ON_MS, 0);
    } else if (ev & VM_SESSION_EV_GOAL) {
        vibration_pattern(GOAL_VIBE_PULSES, GOAL_VIBE_ON_MS, GOAL_VIBE_OFF_MS);
    }
    return ev != 0;
}

// Daily step goal reached (once per day): same vibration as a session goal.
// Returns true if the screen should wake to show it.
static bool steps_notice_update(void)
{
    static bool last;
    bool now = steps_goal_popup_pending();
    bool rising = now && !last;
    last = now;
    if (rising) vibration_pattern(GOAL_VIBE_PULSES, GOAL_VIBE_ON_MS, GOAL_VIBE_OFF_MS);
    return rising;
}

#if VM_TOUCH_DEBUG
// Wraps the touch driver's read function and logs press/release with the
// coordinates LVGL receives (after mirroring). Top-left should be ~(0,0).
static void (*s_touch_read_orig)(lv_indev_drv_t *, lv_indev_data_t *);

static void touch_read_debug(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    static lv_indev_state_t last = LV_INDEV_STATE_RELEASED;
    s_touch_read_orig(drv, data);
    if (data->state != last) {
        ESP_LOGI(TAG, "Toque %s en x=%d y=%d",
                 data->state == LV_INDEV_STATE_PRESSED ? "PULSAR" : "soltar",
                 (int)data->point.x, (int)data->point.y);
        last = data->state;
    }
}
#endif

static void refresh_ui(void)
{
    vm_state_t s = vm_state_get();
    vm_activity_summary_t act;
    activity_get_summary(&act);
    vm_ui_refresh(&s, &act, esp_timer_get_time() / 1000);
}

void task_display(void *pvParameters)
{
    (void)pvParameters;
    vibration_init();

    // 1. SPI interface -> ST7789V
    esp_lcd_panel_io_handle_t lcd_io = NULL;
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = TFT_DC,
        .cs_gpio_num = TFT_CS,
        .pclk_hz = 40 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)TFT_SPI_HOST, &io_config, &lcd_io) != ESP_OK) {
        ESP_LOGE(TAG, "Error creando panel IO SPI.");
        vTaskDelete(NULL);
    }

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    if (esp_lcd_new_panel_st7789(lcd_io, &panel_config, &s_lcd_panel) != ESP_OK) {
        ESP_LOGE(TAG, "Error creando driver ST7789V.");
        vTaskDelete(NULL);
    }
    esp_lcd_panel_reset(s_lcd_panel);
    esp_lcd_panel_init(s_lcd_panel);
    esp_lcd_panel_invert_color(s_lcd_panel, true);
    esp_lcd_panel_set_gap(s_lcd_panel, 0, 0);
    esp_lcd_panel_disp_on_off(s_lcd_panel, true);

    // 2. FT6336U capacitive touch on I2C_NUM_1
    esp_lcd_panel_io_handle_t tp_io = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    tp_io_config.scl_speed_hz = I2C_TOUCH_FREQ_HZ;

    esp_lcd_touch_handle_t tp_handle = NULL;
    if (i2c_touch_bus_handle &&
        esp_lcd_new_panel_io_i2c(i2c_touch_bus_handle, &tp_io_config, &tp_io) == ESP_OK) {
        esp_lcd_touch_config_t tp_cfg = {
            .x_max = LCD_H_RES,
            .y_max = LCD_V_RES,
            .rst_gpio_num = -1,
            .int_gpio_num = TOUCH_IRQ_PIN,
            .levels = { .interrupt = 0 },
            .flags = {
                .swap_xy  = VM_TOUCH_SWAP_XY,
                // Rotating the image 180° flips the touch mapping once more
                .mirror_x = VM_TOUCH_MIRROR_X ^ VM_DISPLAY_ROTATE_180,
                .mirror_y = VM_TOUCH_MIRROR_Y ^ VM_DISPLAY_ROTATE_180,
            },
        };
        if (esp_lcd_touch_new_i2c_ft5x06(tp_io, &tp_cfg, &tp_handle) != ESP_OK) {
            ESP_LOGW(TAG, "FT6336U no respondió, continuando sin táctil.");
            tp_handle = NULL;
        }
    }

    // 3. LVGL port
    lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    lvgl_cfg.task_stack = 8192;     // tap handlers build pop-ups and write NVS (session start/stop)
    if (lvgl_port_init(&lvgl_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Error iniciando esp_lvgl_port.");
        vTaskDelete(NULL);
    }

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = lcd_io,
        .panel_handle = s_lcd_panel,
        .buffer_size = LCD_H_RES * 40,
        .double_buffer = true,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = { .swap_xy = false,
                      .mirror_x = VM_DISPLAY_ROTATE_180, .mirror_y = VM_DISPLAY_ROTATE_180 },
        .flags = { .buff_dma = true },
    };
    lv_disp_t *disp = lvgl_port_add_disp(&disp_cfg);

    if (tp_handle) {
        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp = disp,
            .handle = tp_handle,
        };
        lv_indev_t *touch = lvgl_port_add_touch(&touch_cfg);
#if VM_TOUCH_DEBUG
        if (touch && touch->driver && touch->driver->read_cb) {
            s_touch_read_orig = touch->driver->read_cb;
            touch->driver->read_cb = touch_read_debug;
        }
#else
        (void)touch;
#endif
    }

    // 4. Build the face and switch the screen on
    if (lvgl_port_lock(0)) {
        vm_ui_create(disp);
        refresh_ui();
        lv_disp_trig_activity(disp);
        display_set_power(true);
        lvgl_port_unlock();
    }

    // 5. Refresh loop and sleep on inactivity
    while (1) {
        EventBits_t ev = xEventGroupClearBits(g_events, DISPLAY_WAKE_BIT);
        bool external_wake = (ev & DISPLAY_WAKE_BIT) != 0;

        // Falls, reminders and session checks run whether the screen is on or off
        if (fall_update()) external_wake = true;
        if (reminders_update()) external_wake = true;
        if (session_update()) external_wake = true;
        if (steps_notice_update()) external_wake = true;

        if (lvgl_port_lock(50)) {
            uint32_t inactive_ms = lv_disp_get_inactive_time(disp);

            if (!s_display_awake) {
                if (inactive_ms < 250 || external_wake) {
                    lv_disp_trig_activity(disp);
                    refresh_ui();
                    display_set_power(true);
                    lvgl_port_unlock();
                    vTaskDelay(pdMS_TO_TICKS(150));
                    continue;
                }
            } else {
                if (external_wake) {
                    lv_disp_trig_activity(disp);
                    inactive_ms = 0;
                }
                refresh_ui();

                // Stay on while a reminder, WiFi setup or "¿Sigues...?" is shown
                if (!vm_ui_keep_awake() && inactive_ms >= DISPLAY_TIMEOUT_MS) {
                    vm_ui_go_home();            // wake up on the face, not a menu
                    lv_refr_now(disp);          // draw it before the panel goes off
                    display_set_power(false);
                    lvgl_port_unlock();
                    vTaskDelay(pdMS_TO_TICKS(150));
                    continue;
                }
            }
            lvgl_port_unlock();
        }

        vTaskDelay(pdMS_TO_TICKS(s_display_awake ? 250 : 120));
    }
}
