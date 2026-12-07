#include "vibration.h"

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"

#include "board_config.h"

static const char *TAG = "VitaMove_Vibe";

static esp_timer_handle_t s_timer = NULL;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t  s_pulses_left;      // pulses still to start (current one excluded)
static uint32_t s_on_ms, s_off_ms;
static bool     s_motor_on;

static void motor(bool on)
{
    gpio_set_level(MOTOR_PIN, on ? 1 : 0);
}

// esp_timer task: end of an "on" or "off" step
static void step_cb(void *arg)
{
    (void)arg;
    uint64_t next_us = 0;

    portENTER_CRITICAL(&s_lock);
    if (s_motor_on) {
        s_motor_on = false;
        if (s_pulses_left > 0) next_us = (uint64_t)s_off_ms * 1000ULL;
    } else if (s_pulses_left > 0) {
        s_pulses_left--;
        s_motor_on = true;
        next_us = (uint64_t)s_on_ms * 1000ULL;
    }
    bool on = s_motor_on;
    portEXIT_CRITICAL(&s_lock);

    motor(on);
    if (next_us) esp_timer_start_once(s_timer, next_us);
}

esp_err_t vibration_init(void)
{
    if (s_timer) return ESP_OK;
    const esp_timer_create_args_t args = { .callback = step_cb, .name = "vibration" };
    esp_err_t err = esp_timer_create(&args, &s_timer);
    if (err != ESP_OK) ESP_LOGE(TAG, "No se pudo crear el temporizador (%s).", esp_err_to_name(err));
    motor(false);
    return err;
}

esp_err_t vibration_pattern(uint8_t pulses, uint32_t on_ms, uint32_t off_ms)
{
    if (!s_timer) return ESP_ERR_INVALID_STATE;
    if (pulses == 0 || on_ms == 0) return ESP_ERR_INVALID_ARG;

    esp_timer_stop(s_timer);            // returns an error if idle: fine
    portENTER_CRITICAL(&s_lock);
    s_pulses_left = pulses - 1;         // the first pulse starts now
    s_on_ms  = on_ms;
    s_off_ms = off_ms;
    s_motor_on = true;
    portEXIT_CRITICAL(&s_lock);

    motor(true);
    return esp_timer_start_once(s_timer, (uint64_t)on_ms * 1000ULL);
}

void vibration_stop(void)
{
    if (s_timer) esp_timer_stop(s_timer);
    portENTER_CRITICAL(&s_lock);
    s_pulses_left = 0;
    s_motor_on = false;
    portEXIT_CRITICAL(&s_lock);
    motor(false);
}
