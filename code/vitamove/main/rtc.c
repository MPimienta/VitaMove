#include "rtc.h"
#include "board_config.h"
#include "app_config.h"
#include "app_state.h"
#include "hw_init.h"

#include <string.h>
#include <stdlib.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "VitaMove_RTC";

// Registros RTC NXP PCF8563
#define PCF8563_REG_CTRL1           0x00
#define PCF8563_REG_CTRL2           0x01
#define PCF8563_REG_VL_SECONDS      0x02
#define PCF8563_REG_ALARM_MIN       0x09
#define PCF8563_CTRL2_AF            (1 << 3)   // Alarm Flag
#define PCF8563_CTRL2_AIE           (1 << 1)   // Alarm Interrupt Enable

static i2c_master_dev_handle_t s_rtc_dev = NULL;

static inline uint8_t dec_to_bcd(int val)
{
    return (uint8_t)(((val / 10) << 4) | (val % 10));
}

static inline int bcd_to_dec(uint8_t bcd)
{
    return ((bcd >> 4) * 10) + (bcd & 0x0F);
}

static esp_err_t rtc_write_reg(uint8_t reg, uint8_t val)
{
    if (!s_rtc_dev) return ESP_ERR_INVALID_STATE;
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_rtc_dev, buf, sizeof(buf), 100);
}

static esp_err_t rtc_read_regs(uint8_t start_reg, uint8_t *data, size_t len)
{
    if (!s_rtc_dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(s_rtc_dev, &start_reg, 1, data, len, 100);
}

esp_err_t rtc_set_time(const struct tm *t)
{
    if (!s_rtc_dev || !t) return ESP_ERR_INVALID_ARG;

    int year_2d = (t->tm_year >= 100) ? (t->tm_year - 100) : 26;
    uint8_t buf[8];
    buf[0] = PCF8563_REG_VL_SECONDS;
    buf[1] = dec_to_bcd(t->tm_sec) & 0x7F;          // Bit 7 (VL) = 0 -> reloj válido
    buf[2] = dec_to_bcd(t->tm_min) & 0x7F;
    buf[3] = dec_to_bcd(t->tm_hour) & 0x3F;
    buf[4] = dec_to_bcd(t->tm_mday) & 0x3F;
    buf[5] = (uint8_t)(t->tm_wday & 0x07);
    buf[6] = dec_to_bcd(t->tm_mon + 1) & 0x1F;
    buf[7] = dec_to_bcd(year_2d % 100);

    esp_err_t err = i2c_master_transmit(s_rtc_dev, buf, sizeof(buf), 100);
    if (err == ESP_OK) {
        vm_state_set_time(t);
    }
    return err;
}

esp_err_t rtc_get_time(struct tm *out_tm)
{
    if (!s_rtc_dev || !out_tm) return ESP_ERR_INVALID_ARG;

    uint8_t raw[7] = { 0 };
    esp_err_t err = rtc_read_regs(PCF8563_REG_VL_SECONDS, raw, sizeof(raw));
    if (err != ESP_OK) return err;

    bool voltage_low = (raw[0] & 0x80) != 0;
    memset(out_tm, 0, sizeof(*out_tm));
    out_tm->tm_sec  = bcd_to_dec(raw[0] & 0x7F);
    out_tm->tm_min  = bcd_to_dec(raw[1] & 0x7F);
    out_tm->tm_hour = bcd_to_dec(raw[2] & 0x3F);
    out_tm->tm_mday = bcd_to_dec(raw[3] & 0x3F);
    out_tm->tm_wday = raw[4] & 0x07;
    out_tm->tm_mon  = bcd_to_dec(raw[5] & 0x1F) - 1;
    out_tm->tm_year = bcd_to_dec(raw[6]) + 100;

    return voltage_low ? ESP_ERR_INVALID_RESPONSE : ESP_OK;
}

void vm_rtc_set_reminder(uint8_t hour, uint8_t min, const char *label)
{
    if (hour > 23 || min > 59) return;

    if (s_rtc_dev) {
        uint8_t alarm_buf[5] = {
            PCF8563_REG_ALARM_MIN,
            (uint8_t)(dec_to_bcd(min) & 0x7F),   // AE_M = 0 -> comparar minuto
            (uint8_t)(dec_to_bcd(hour) & 0x3F),  // AE_H = 0 -> comparar hora
            0x80,                                // AE_D = 1 -> diario
            0x80                                 // AE_W = 1 -> diario
        };
        i2c_master_transmit(s_rtc_dev, alarm_buf, sizeof(alarm_buf), 100);
        rtc_write_reg(PCF8563_REG_CTRL2, PCF8563_CTRL2_AIE);
    }

    vm_state_set_alarm(hour, min, label);
    ESP_LOGI(TAG, "Recordatorio programado a las %02u:%02u (%s)",
             hour, min, (label && label[0]) ? label : "Ejercicio / Medicacion");
}

void vm_rtc_clear_reminder(void)
{
    if (s_rtc_dev) {
        uint8_t ctrl2 = 0;
        if (rtc_read_regs(PCF8563_REG_CTRL2, &ctrl2, 1) == ESP_OK) {
            ctrl2 &= ~PCF8563_CTRL2_AF;
            rtc_write_reg(PCF8563_REG_CTRL2, ctrl2);
        }
    }
    vm_state_clear_alarm();
}

esp_err_t pcf8563_init(void)
{
    if (!i2c_bus_0_handle) return ESP_ERR_INVALID_STATE;

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = ADDR_PCF8563,
        .scl_speed_hz    = I2C_MASTER_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(i2c_bus_0_handle, &dev_cfg, &s_rtc_dev);
    if (err != ESP_OK) return err;

    rtc_write_reg(PCF8563_REG_CTRL1, 0x00);
    rtc_write_reg(PCF8563_REG_CTRL2, 0x00);

    setenv("TZ", TZ_SPAIN, 1);
    tzset();

    struct tm now = { 0 };
    err = rtc_get_time(&now);
    if (err == ESP_OK && now.tm_year >= 125) {
        time_t epoch = mktime(&now);
        struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
        settimeofday(&tv, NULL);
        vm_state_set_time(&now);

        ESP_LOGI(TAG, "PCF8563 listo: %02d/%02d/%04d %02d:%02d:%02d",
                 now.tm_mday, now.tm_mon + 1, now.tm_year + 1900,
                 now.tm_hour, now.tm_min, now.tm_sec);
    } else {
        struct tm fallback = {
            .tm_year = 2026 - 1900, .tm_mon = 11, .tm_mday = 2,
            .tm_hour = 12, .tm_min = 0, .tm_sec = 0, .tm_wday = 3
        };
        rtc_set_time(&fallback);
        ESP_LOGW(TAG, "PCF8563 sin hora previa válida (VL=1). Esperando SNTP...");
    }
    return ESP_OK;
}

void task_rtc(void *pvParameters)
{
    if (pcf8563_init() != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo inicializar el RTC PCF8563.");
        vTaskDelete(NULL);
    }

    // Recordatorio inicial de prueba (sobrescribible vía RPC desde Telegram/ThingsBoard)
    vm_rtc_set_reminder(18, 0, "Paseo terapeutico");

    int last_triggered_min = -1;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        struct tm now = { 0 };
        if (rtc_get_time(&now) == ESP_OK) {
            uint8_t ctrl2 = 0;
            bool hw_af = false;
            if (rtc_read_regs(PCF8563_REG_CTRL2, &ctrl2, 1) == ESP_OK) {
                hw_af = (ctrl2 & PCF8563_CTRL2_AF) != 0;
            }

            vm_state_set_time(&now);

            if (vm_state_evaluate_alarm(&now, hw_af, &last_triggered_min)) {
                ESP_LOGI(TAG, "¡RECORDATORIO RTC ACTIVADO! %02d:%02d", now.tm_hour, now.tm_min);
                rtc_write_reg(PCF8563_REG_CTRL2, ctrl2 & ~PCF8563_CTRL2_AF);
                vm_display_wake();
            }
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));
    }
}