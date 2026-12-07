#include "display.h"
#include "display_ui.h"
#include "board_config.h"
#include "app_config.h"
#include "app_state.h"
#include "activity.h"
#include "hw_init.h"
#include "rtc.h"
#include "vibration.h"

#include <stdio.h>
#include <stdbool.h>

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

// Reminder vibration: 3 pulses now, repeated every 30 s while the pop-up is
// up, for at most 5 minutes (the pop-up itself stays until dismissed).
#define ALARM_VIBE_PULSES       3
#define ALARM_VIBE_ON_MS        400
#define ALARM_VIBE_OFF_MS       250
#define ALARM_VIBE_REPEAT_MS    30000
#define ALARM_VIBE_MAX_MS       (5 * 60 * 1000)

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

// Runs inside an LVGL event (lock already held)
static void on_reminder_dismissed(void)
{
    vm_rtc_clear_reminder();
    ESP_LOGI(TAG, "Recordatorio silenciado por el usuario.");
}

// Called every loop: starts, repeats and stops the reminder vibration
static void alarm_vibration_update(bool alarm_active)
{
    static bool    was_active = false;
    static int64_t started_ms = 0, last_ms = 0;
    int64_t now = esp_timer_get_time() / 1000;

    if (alarm_active) {
        if (!was_active) {
            started_ms = now;
            last_ms = now - ALARM_VIBE_REPEAT_MS;       // vibrate right away
        }
        if (now - last_ms >= ALARM_VIBE_REPEAT_MS && now - started_ms <= ALARM_VIBE_MAX_MS) {
            vibration_pattern(ALARM_VIBE_PULSES, ALARM_VIBE_ON_MS, ALARM_VIBE_OFF_MS);
            last_ms = now;
        }
    } else if (was_active) {
        vibration_stop();
    }
    was_active = alarm_active;
}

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
            .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
        };
        if (esp_lcd_touch_new_i2c_ft5x06(tp_io, &tp_cfg, &tp_handle) != ESP_OK) {
            ESP_LOGW(TAG, "FT6336U no respondió, continuando sin táctil.");
            tp_handle = NULL;
        }
    }

    // 3. LVGL port
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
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
        .rotation = { .swap_xy = false, .mirror_x = false, .mirror_y = false },
        .flags = { .buff_dma = true },
    };
    lv_disp_t *disp = lvgl_port_add_disp(&disp_cfg);

    if (tp_handle) {
        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp = disp,
            .handle = tp_handle,
        };
        lvgl_port_add_touch(&touch_cfg);
    }

    // 4. Build the face and switch the screen on
    if (lvgl_port_lock(0)) {
        vm_ui_create(disp, on_reminder_dismissed);
        refresh_ui();
        lv_disp_trig_activity(disp);
        display_set_power(true);
        lvgl_port_unlock();
    }

    // 5. Refresh loop and sleep on inactivity
    while (1) {
        EventBits_t ev = xEventGroupClearBits(g_events, DISPLAY_WAKE_BIT);
        bool external_wake = (ev & DISPLAY_WAKE_BIT) != 0;

        // Vibration does not depend on the screen state or the LVGL lock
        alarm_vibration_update(vm_state_get().alarm_triggered);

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

                // Stay on while a pop-up (reminder / WiFi setup) is shown
                if (!vm_ui_popup_visible() && inactive_ms >= DISPLAY_TIMEOUT_MS) {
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
