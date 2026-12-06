#include "display.h"
#include "board_config.h"
#include "app_config.h"
#include "app_state.h"
#include "hw_init.h"
#include "rtc.h"

#include <stdio.h>
#include <stdbool.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch_ft5x06.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

static const char *TAG = "VitaMove_Display";

typedef struct {
    lv_obj_t *lbl_wifi;
    lv_obj_t *lbl_gps;
    lv_obj_t *lbl_bat;
    lv_obj_t *lbl_energy;
    lv_obj_t *lbl_time;
    lv_obj_t *lbl_sec;
    lv_obj_t *lbl_date;
    lv_obj_t *card_status;
    lv_obj_t *lbl_activity;
    lv_obj_t *lbl_reminder;
    lv_obj_t *btn_dismiss;
} vm_ui_t;

static vm_ui_t s_ui;
static esp_lcd_panel_handle_t s_lcd_panel = NULL;
static bool s_display_awake = false;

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

static void btn_dismiss_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        vm_rtc_clear_reminder();
        ESP_LOGI(TAG, "Recordatorio silenciado por el usuario.");
    }
}

static void ui_create(lv_disp_t *disp)
{
    lv_obj_t *scr = lv_disp_get_scr_act(disp);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0D1117), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Barra superior: WiFi | GPS | Batería
    s_ui.lbl_wifi = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_wifi, "WiFi: --");
    lv_obj_set_style_text_color(s_ui.lbl_wifi, lv_color_hex(0x8B949E), 0);
    lv_obj_align(s_ui.lbl_wifi, LV_ALIGN_TOP_LEFT, 10, 8);

    s_ui.lbl_gps = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_gps, "BLE --");
    lv_obj_set_style_text_color(s_ui.lbl_gps, lv_color_hex(0x8B949E), 0);
    lv_obj_align(s_ui.lbl_gps, LV_ALIGN_TOP_MID, 0, 8);

    s_ui.lbl_bat = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_bat, "--%");
    lv_obj_set_style_text_color(s_ui.lbl_bat, lv_color_hex(0x58A6FF), 0);
    lv_obj_align(s_ui.lbl_bat, LV_ALIGN_TOP_RIGHT, -10, 8);

    s_ui.lbl_energy = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_energy, "Bateria: sin lectura");
    lv_obj_set_style_text_color(s_ui.lbl_energy, lv_color_hex(0x8B949E), 0);
    lv_obj_align(s_ui.lbl_energy, LV_ALIGN_TOP_MID, 0, 30);

    // Bloque central: Hora grande + Segundos + Fecha
    s_ui.lbl_time = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_time, "--:--");
    lv_obj_set_style_text_color(s_ui.lbl_time, lv_color_hex(0xF0F6FC), 0);
#if LV_FONT_MONTSERRAT_48
    lv_obj_set_style_text_font(s_ui.lbl_time, &lv_font_montserrat_48, 0);
#endif
    lv_obj_align(s_ui.lbl_time, LV_ALIGN_CENTER, -14, -34);

    s_ui.lbl_sec = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_sec, ":00");
    lv_obj_set_style_text_color(s_ui.lbl_sec, lv_color_hex(0x58A6FF), 0);
#if LV_FONT_MONTSERRAT_20
    lv_obj_set_style_text_font(s_ui.lbl_sec, &lv_font_montserrat_20, 0);
#endif
    lv_obj_align_to(s_ui.lbl_sec, s_ui.lbl_time, LV_ALIGN_OUT_RIGHT_BOTTOM, 4, -6);

    s_ui.lbl_date = lv_label_create(scr);
    lv_label_set_text(s_ui.lbl_date, "Sincronizando hora...");
    lv_obj_set_style_text_color(s_ui.lbl_date, lv_color_hex(0x8B949E), 0);
#if LV_FONT_MONTSERRAT_16
    lv_obj_set_style_text_font(s_ui.lbl_date, &lv_font_montserrat_16, 0);
#endif
    lv_obj_align(s_ui.lbl_date, LV_ALIGN_CENTER, 0, 8);

    // Tarjeta inferior: Actividad y Recordatorio
    s_ui.card_status = lv_obj_create(scr);
    lv_obj_set_size(s_ui.card_status, 220, 88);
    lv_obj_align(s_ui.card_status, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(s_ui.card_status, lv_color_hex(0x161B22), 0);
    lv_obj_set_style_border_color(s_ui.card_status, lv_color_hex(0x30363D), 0);
    lv_obj_set_style_border_width(s_ui.card_status, 1, 0);
    lv_obj_set_style_radius(s_ui.card_status, 12, 0);
    lv_obj_set_style_pad_all(s_ui.card_status, 8, 0);
    lv_obj_clear_flag(s_ui.card_status, LV_OBJ_FLAG_SCROLLABLE);

    s_ui.lbl_activity = lv_label_create(s_ui.card_status);
    lv_label_set_text(s_ui.lbl_activity, "Actividad: En reposo");
    lv_obj_set_style_text_color(s_ui.lbl_activity, lv_color_hex(0x3FB950), 0);
    lv_obj_align(s_ui.lbl_activity, LV_ALIGN_TOP_LEFT, 2, 2);

    s_ui.lbl_reminder = lv_label_create(s_ui.card_status);
    lv_label_set_text(s_ui.lbl_reminder, "Aviso: --:--");
    lv_obj_set_style_text_color(s_ui.lbl_reminder, lv_color_hex(0xC9D1D9), 0);
    lv_label_set_long_mode(s_ui.lbl_reminder, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_ui.lbl_reminder, 200);
    lv_obj_align(s_ui.lbl_reminder, LV_ALIGN_TOP_LEFT, 2, 26);

    s_ui.btn_dismiss = lv_btn_create(s_ui.card_status);
    lv_obj_set_size(s_ui.btn_dismiss, 196, 30);
    lv_obj_align(s_ui.btn_dismiss, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(s_ui.btn_dismiss, lv_color_hex(0xDA3633), 0);
    lv_obj_add_event_cb(s_ui.btn_dismiss, btn_dismiss_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(s_ui.btn_dismiss, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *lbl_btn = lv_label_create(s_ui.btn_dismiss);
    lv_label_set_text(lbl_btn, "ENTENDIDO");
    lv_obj_center(lbl_btn);
}

static void ui_refresh(void)
{
    static const char *DIAS[]  = { "Dom", "Lun", "Mar", "Mie", "Jue", "Vie", "Sab" };
    static const char *MESES[] = { "Ene", "Feb", "Mar", "Abr", "May", "Jun",
                                   "Jul", "Ago", "Sep", "Oct", "Nov", "Dic" };

    vm_state_t s = vm_state_get();
    char buf[64];

    // WiFi
    if (s.wifi_connected) {
        lv_label_set_text(s_ui.lbl_wifi, "WiFi OK");
        lv_obj_set_style_text_color(s_ui.lbl_wifi, lv_color_hex(0x3FB950), 0);
    } else {
        lv_label_set_text(s_ui.lbl_wifi, "Sin WiFi");
        lv_obj_set_style_text_color(s_ui.lbl_wifi, lv_color_hex(0xF85149), 0);
    }

    // GPS (vía BLE)
    if (s.gps_valid) {
        lv_label_set_text(s_ui.lbl_gps, "GPS OK");
        lv_obj_set_style_text_color(s_ui.lbl_gps, lv_color_hex(0x3FB950), 0);
    } else {
        lv_label_set_text(s_ui.lbl_gps, "BLE --");
        lv_obj_set_style_text_color(s_ui.lbl_gps, lv_color_hex(0x8B949E), 0);
    }

    // Batería
    if (s.battery_valid)
        snprintf(buf, sizeof(buf), "%u%%%s", s.battery_pct, s.charging ? "+" : "");
    else snprintf(buf, sizeof(buf), "--%%");
    lv_label_set_text(s_ui.lbl_bat, buf);
    lv_obj_set_style_text_color(s_ui.lbl_bat,
        (s.battery_valid && s.battery_pct <= 20 && !s.charging) ? lv_color_hex(0xF85149) : lv_color_hex(0x58A6FF), 0);

    // Power source first: USB/charging are known even without a valid gauge reading
    if (s.charging) snprintf(buf, sizeof(buf), "Cargando");
    else if (s.usb_connected) snprintf(buf, sizeof(buf), "%s",
        strcmp(s.battery_state, "full") == 0 ? "Completa - USB" : "Alimentacion USB");
    else if (!s.battery_valid) snprintf(buf, sizeof(buf), "Bateria: sin lectura");
    else if (s.battery_remaining_min < 0) snprintf(buf, sizeof(buf), "Autonomia: calculando...");
    else snprintf(buf, sizeof(buf), "Aprox. %dh %02dmin", s.battery_remaining_min / 60, s.battery_remaining_min % 60);
    lv_label_set_text(s_ui.lbl_energy, buf);

    // Reloj RTC
    if (s.time_valid) {
        snprintf(buf, sizeof(buf), "%02d:%02d", s.rtc_time.tm_hour, s.rtc_time.tm_min);
        lv_label_set_text(s_ui.lbl_time, buf);

        snprintf(buf, sizeof(buf), ":%02d", s.rtc_time.tm_sec);
        lv_label_set_text(s_ui.lbl_sec, buf);

        int wday = (s.rtc_time.tm_wday >= 0 && s.rtc_time.tm_wday < 7) ? s.rtc_time.tm_wday : 0;
        int mon  = (s.rtc_time.tm_mon  >= 0 && s.rtc_time.tm_mon  < 12) ? s.rtc_time.tm_mon : 0;
        snprintf(buf, sizeof(buf), "%s, %02d %s %04d",
                 DIAS[wday], s.rtc_time.tm_mday, MESES[mon], s.rtc_time.tm_year + 1900);
        lv_label_set_text(s_ui.lbl_date, buf);
    }

    // Recordatorio activo vs estado de actividad
    if (s.alarm_triggered) {
        lv_obj_set_style_bg_color(s_ui.card_status, lv_color_hex(0x3D1E20), 0);
        lv_obj_set_style_border_color(s_ui.card_status, lv_color_hex(0xF85149), 0);
        lv_label_set_text(s_ui.lbl_activity, "RECORDATORIO:");
        lv_obj_set_style_text_color(s_ui.lbl_activity, lv_color_hex(0xFFA657), 0);
        lv_label_set_text(s_ui.lbl_reminder, s.alarm_label);
        lv_obj_clear_flag(s_ui.btn_dismiss, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_set_style_bg_color(s_ui.card_status, lv_color_hex(0x161B22), 0);
        lv_obj_set_style_border_color(s_ui.card_status, lv_color_hex(0x30363D), 0);
        lv_obj_add_flag(s_ui.btn_dismiss, LV_OBJ_FLAG_HIDDEN);

        int32_t mag2 = (int32_t)s.accel_x * s.accel_x +
                       (int32_t)s.accel_y * s.accel_y +
                       (int32_t)s.accel_z * s.accel_z;
        bool moving = (mag2 > 1350000L || (mag2 > 0 && mag2 < 750000L));
        lv_label_set_text(s_ui.lbl_activity, moving ? "Actividad: En movimiento" : "Actividad: En reposo");
        lv_obj_set_style_text_color(s_ui.lbl_activity,
            moving ? lv_color_hex(0x3FB950) : lv_color_hex(0x8B949E), 0);

        if (s.alarm_enabled) {
            snprintf(buf, sizeof(buf), "Aviso %02u:%02u - %s",
                     s.alarm_hour, s.alarm_min, s.alarm_label);
            lv_label_set_text(s_ui.lbl_reminder, buf);
        } else {
            lv_label_set_text(s_ui.lbl_reminder, "Sin avisos pendientes");
        }
    }
}

void task_display(void *pvParameters)
{
    // 1. Interfaz SPI -> ST7789V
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

    // 2. Panel táctil capacitivo FT6336U en I2C_NUM_1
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

    // 3. Inicializar LVGL Port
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

    // 4. Construir UI y encender pantalla
    if (lvgl_port_lock(0)) {
        ui_create(disp);
        ui_refresh();
        lv_disp_trig_activity(disp);
        lvgl_port_unlock();
    }
    display_set_power(true);

    // 5. Bucle de refresco y suspensión por inactividad
    while (1) {
        EventBits_t ev = xEventGroupClearBits(g_events, DISPLAY_WAKE_BIT);
        bool external_wake = (ev & DISPLAY_WAKE_BIT) != 0;

        if (lvgl_port_lock(50)) {
            uint32_t inactive_ms = lv_disp_get_inactive_time(disp);

            if (!s_display_awake) {
                if (inactive_ms < 250 || external_wake) {
                    lv_disp_trig_activity(disp);
                    ui_refresh();
                    lvgl_port_unlock();
                    display_set_power(true);
                    vTaskDelay(pdMS_TO_TICKS(150));
                    continue;
                }
            } else {
                if (external_wake) {
                    lv_disp_trig_activity(disp);
                    inactive_ms = 0;
                }
                ui_refresh();

                vm_state_t st = vm_state_get();
                if (!st.alarm_triggered && inactive_ms >= DISPLAY_TIMEOUT_MS) {
                    lvgl_port_unlock();
                    display_set_power(false);
                    vTaskDelay(pdMS_TO_TICKS(150));
                    continue;
                }
            }
            lvgl_port_unlock();
        }

        vTaskDelay(pdMS_TO_TICKS(s_display_awake ? 250 : 120));
    }
}
