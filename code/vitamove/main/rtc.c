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
#define PCF8563_VL_BIT              0x80       // Seconds reg: clock integrity lost

// Any year before this means the system clock was never set
#define RTC_MIN_VALID_YEAR          2025

// Reminders no longer use the PCF8563 hardware alarm: there can be many of
// them and they are scheduled in software (reminders.c). The chip's alarm and
// its interrupt stay disabled (CTRL2 = 0). It could be used again later to
// wake the watch from deep sleep for the next reminder.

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

// Decodes the 7 time registers (0x02..0x08). Returns false if VL is set.
static bool decode_time(const uint8_t raw[7], struct tm *out_tm)
{
    memset(out_tm, 0, sizeof(*out_tm));
    out_tm->tm_sec   = bcd_to_dec(raw[0] & 0x7F);
    out_tm->tm_min   = bcd_to_dec(raw[1] & 0x7F);
    out_tm->tm_hour  = bcd_to_dec(raw[2] & 0x3F);
    out_tm->tm_mday  = bcd_to_dec(raw[3] & 0x3F);
    out_tm->tm_wday  = raw[4] & 0x07;
    out_tm->tm_mon   = bcd_to_dec(raw[5] & 0x1F) - 1;
    out_tm->tm_year  = bcd_to_dec(raw[6]) + 100;
    out_tm->tm_isdst = -1;   // RTC holds local time: let mktime() work out DST
    return (raw[0] & PCF8563_VL_BIT) == 0;
}

esp_err_t rtc_set_time(const struct tm *t)
{
    if (!t) return ESP_ERR_INVALID_ARG;
    if (!s_rtc_dev) return ESP_ERR_INVALID_STATE;
    if (t->tm_year < 100 || t->tm_year > 199) return ESP_ERR_INVALID_ARG;   // 2000..2099 only

    uint8_t buf[8];
    buf[0] = PCF8563_REG_VL_SECONDS;
    buf[1] = dec_to_bcd(t->tm_sec) & 0x7F;          // Bit 7 (VL) = 0 -> reloj válido
    buf[2] = dec_to_bcd(t->tm_min) & 0x7F;
    buf[3] = dec_to_bcd(t->tm_hour) & 0x3F;
    buf[4] = dec_to_bcd(t->tm_mday) & 0x3F;
    buf[5] = (uint8_t)(t->tm_wday & 0x07);
    buf[6] = dec_to_bcd(t->tm_mon + 1) & 0x1F;
    buf[7] = dec_to_bcd(t->tm_year - 100);

    esp_err_t err = i2c_master_transmit(s_rtc_dev, buf, sizeof(buf), 100);
    if (err == ESP_OK) {
        vm_state_set_time(t);
    }
    return err;
}

esp_err_t rtc_get_time(struct tm *out_tm)
{
    if (!out_tm) return ESP_ERR_INVALID_ARG;

    uint8_t raw[7] = { 0 };
    esp_err_t err = rtc_read_regs(PCF8563_REG_VL_SECONDS, raw, sizeof(raw));
    if (err != ESP_OK) return err;

    return decode_time(raw, out_tm) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

// True once SNTP (or a valid RTC at boot) has set the ESP32 system clock
static bool system_time_valid(struct tm *out_local)
{
    time_t now = time(NULL);
    localtime_r(&now, out_local);
    return out_local->tm_year + 1900 >= RTC_MIN_VALID_YEAR;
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
    rtc_write_reg(PCF8563_REG_CTRL2, 0x00);     // alarm + timer interrupts off, flags cleared

    setenv("TZ", TZ_SPAIN, 1);
    tzset();

    struct tm now = { 0 };
    err = rtc_get_time(&now);
    if (err == ESP_OK && now.tm_year + 1900 >= RTC_MIN_VALID_YEAR) {
        struct tm for_epoch = now;              // mktime() may normalise its argument
        time_t epoch = mktime(&for_epoch);      // tm_isdst = -1 -> correct in summer too
        struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
        settimeofday(&tv, NULL);
        vm_state_set_time(&now);

        ESP_LOGI(TAG, "PCF8563 listo: %02d/%02d/%04d %02d:%02d:%02d",
                 now.tm_mday, now.tm_mon + 1, now.tm_year + 1900,
                 now.tm_hour, now.tm_min, now.tm_sec);
    } else {
        // No invented time: keep VL set and time_valid=false so the screen shows
        // "Esperando la hora" until SNTP provides the real time.
        ESP_LOGW(TAG, "PCF8563 sin hora válida (VL=1 o año incorrecto). Esperando SNTP...");
    }
    return ESP_OK;
}

void task_rtc(void *pvParameters)
{
    (void)pvParameters;
    if (pcf8563_init() != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo inicializar el RTC PCF8563.");
        vTaskDelete(NULL);
    }

    TickType_t last_wake = xTaskGetTickCount();
    while (1) {
        struct tm now = { 0 };
        esp_err_t err = rtc_get_time(&now);

        if (err == ESP_OK) {
            vm_state_set_time(&now);
        } else if (err == ESP_ERR_INVALID_RESPONSE) {
            // RTC has no valid time. If SNTP already set the system clock (e.g. it
            // synced before this task had initialised the RTC), copy it over.
            struct tm sys = { 0 };
            if (system_time_valid(&sys) && rtc_set_time(&sys) == ESP_OK) {
                ESP_LOGI(TAG, "RTC actualizado desde la hora del sistema (SNTP).");
            }
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));
    }
}
