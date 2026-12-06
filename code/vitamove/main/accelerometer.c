#include "accelerometer.h"

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"

#include "app_config.h"
#include "app_state.h"
#include "hw_init.h"
#include "bma423.h"
#include "activity.h"

static const char *TAG = "VitaMove_Accel";

// ============================================================================
// ACELEROMETER (Task 2): BMA423 periodic reading
// ============================================================================
void task_accelerometer(void *pvParameters)
{
    esp_err_t err = bma423_init(i2c_bus_0_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BMA423: fallo de inicialización (%s). Tarea detenida.", esp_err_to_name(err));
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "BMA423 inicializado (±2g, 100 Hz), lectura cada %d ms.", ACCEL_READ_PERIOD_MS);

    bool read_failing = false;
    uint32_t samples = 0;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        int16_t x, y, z;
        err = bma423_read_accel(&x, &y, &z);

        if (err == ESP_OK) {
            vm_state_set_accel(x, y, z);
            activity_add_sample(x, y, z, esp_timer_get_time() / 1000);

            if (read_failing) {
                ESP_LOGI(TAG, "BMA423: lectura recuperada.");
                read_failing = false;
            }

#if ACCEL_LOG_EVERY_N_SAMPLES > 0
            // Debug level: hidden by default. To see it, call
            // esp_log_level_set("VitaMove_Accel", ESP_LOG_DEBUG) and make sure the
            // maximum log level in menuconfig includes Debug.
            if (++samples % ACCEL_LOG_EVERY_N_SAMPLES == 0) {
                ESP_LOGD(TAG, "accel x=%d y=%d z=%d", x, y, z);
            }
#else
            (void)samples;
#endif
        } else if (!read_failing) {
            // Only warns on first failure of a streak to avoid flooding the log
            ESP_LOGW(TAG, "BMA423: fallo de lectura (%s).", esp_err_to_name(err));
            read_failing = true;
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(ACCEL_READ_PERIOD_MS));
    }
}
