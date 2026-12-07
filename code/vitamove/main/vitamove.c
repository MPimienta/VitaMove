#include <stdio.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"

#include "app_config.h"
#include "board_config.h"
#include "app_state.h"
#include "hw_init.h"
#include "pmu.h"
#include "power_management.h"
#include "wifi_manager.h"
#include "ota_manager.h"
#include "telemetry.h"
#include "microphone.h"
#include "speaker.h"
#include "accelerometer.h"
#include "activity.h"
#include "rtc.h"
#include "display.h"

static const char *TAG = "VitaMove_Main";

// ============================================================================
// TODO: TAREAS PENDIENTES (esqueletos)
// ============================================================================
void task_ble(void *pvParameters) { while(1) { vTaskDelay(pdMS_TO_TICKS(1000)); } }


void app_main(void)
{
    ESP_LOGI(TAG, "Iniciando firmware VitaMove v%s para LILYGO T-Watch 2020 V3...", CURRENT_FW_VERSION);

    bool critical_ok = true;   // if something critical fails and in OTA peding -> rollback

    // --- NVS ---
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Fallo al inicializar NVS (%s).", esp_err_to_name(ret));
        critical_ok = false;
    }

    // --- Sync ---
    g_state_mutex = xSemaphoreCreateMutex();
    g_events      = xEventGroupCreate();
    g_cmd_queue   = xQueueCreate(8, sizeof(vm_command_t));
    if (!g_state_mutex || !g_events || !g_cmd_queue) {
        ESP_LOGE(TAG, "No hay memoria para las primitivas de FreeRTOS.");
        critical_ok = false;
    }

    // --- Activity buffer (accelerometer -> telemetry) ---
    // Not critical: without it the watch works, but activity is not sent.
    if (!activity_init()) {
        ESP_LOGE(TAG, "Sin memoria para el buffer de actividad; no se enviará actividad.");
    }

    // --- Pila de red ---
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // --- Hardware ---
    init_gpios();
    ESP_LOGI(TAG, "GPIOs inicializados.");

    if (init_i2c_bus() == ESP_OK) {
        ESP_LOGI(TAG, "Bus I2C 0 inicializado (PMU, Acel, RTC).");
    } else {
        ESP_LOGE(TAG, "Fallo al inicializar el bus I2C 0.");
        critical_ok = false;
    }

    if (init_i2c_touch_bus() == ESP_OK) {
        ESP_LOGI(TAG, "Bus I2C 1 inicializado (Panel Táctil).");
    } else {
        ESP_LOGE(TAG, "Fallo al inicializar el bus I2C 1.");
    }

    if (init_spi_bus() == ESP_OK) {
        ESP_LOGI(TAG, "Bus SPI inicializado para la pantalla.");
    } else {
        ESP_LOGE(TAG, "Fallo al inicializar el bus SPI.");
    }

    if (init_i2s_mic() == ESP_OK) {
        ESP_LOGI(TAG, "Bus I2S (Micrófono PDM) inicializado (canal en reposo).");
    } else {
        ESP_LOGE(TAG, "Fallo al inicializar el micrófono.");
    }

    // --- DiagnosisI2C y PMU ---
    if (i2c_bus_0_handle) {
        ESP_LOGI(TAG, "Dispositivos I2C:");
        scan_i2c_devices();

        if (pmu_init() == ESP_OK) {
            ESP_LOGI(TAG, "PMU AXP202: rail de pantalla (LDO2) activado.");
        } else {
            ESP_LOGE(TAG, "Fallo al configurar el PMU AXP202.");
        }
    }

    // --- WiFi ---
    if (critical_ok) {
        if (wifi_init() == ESP_OK) {
            ESP_LOGI(TAG, "WiFi iniciado.");
        } else {
            ESP_LOGE(TAG, "Fallo al iniciar WiFi.");
        }
    }

    // --- Confirm or revert firmware if coming from OTA ---
    ota_confirm_or_rollback(critical_ok);
    if (!critical_ok) {
        ESP_LOGE(TAG, "Arranque con fallos críticos, no se lanzan las tareas.");
        return;
    }

    // --- Tasks ---
    // Mic before the display, so the first tap already finds its task.
    // Not critical: without it the watch works, but voice commands don't.
    if (mic_start() != ESP_OK) {
        ESP_LOGE(TAG, "Micrófono no disponible; comandos de voz desactivados.");
    }

    // Not critical either: without it there are no sounds, only vibration
    if (speaker_init() == ESP_OK) {
        speaker_start_test_task();      // only if SPEAKER_DEBUG_TEST_PERIOD_MS > 0
    } else {
        ESP_LOGE(TAG, "Altavoz no disponible.");
    }

    xTaskCreate(task_power_management, "Power_Task", 4096, NULL, 6, NULL);
    xTaskCreate(task_display, "Display_Task", 4096, NULL, 5, NULL);
    xTaskCreate(task_accelerometer, "Accel_Task", 4096, NULL, 5, NULL);
    xTaskCreate(task_rtc, "RTC_Task", 4096, NULL, 5, NULL);
    xTaskCreate(task_telemetry, "Telemetry_Task", 8192, NULL, 4, NULL);
    xTaskCreate(task_ble, "BLE_Task", 4096, NULL, 4, NULL);
    xTaskCreate(task_ota, "OTA_Task", 10240, NULL, 3, NULL);
}
