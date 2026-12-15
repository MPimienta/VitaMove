#include <stdio.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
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
#include "accelerometer.h"
#include "activity.h"
#include "activity_catalog.h"
#include "activity_session.h"
#include "reminders.h"
#include "fall_alert.h"
#include "steps.h"
#include "rtc.h"
#include "display.h"
#include "vm_pm.h"
#include "ble_beacon.h"

static const char *TAG = "VitaMove_Main";

// Fall help notice: wake the telemetry task so it is sent at once
static void fall_urgent_notify(void)
{
    if (g_events) xEventGroupSetBits(g_events, TELEMETRY_URGENT_BIT);
}

// ============================================================================
// TODO: TAREAS PENDIENTES (esqueletos)
// ============================================================================
// Placeholder, not started (see the task list): the microphone doesn't work
void task_microphone(void *pvParameters) { while(1) { vTaskDelay(portMAX_DELAY); } }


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

    // --- Activities the user can start (saved list or defaults) ---
    // After NVS: also closes a session that a reboot interrupted.
    activity_catalog_init();
    activity_session_init();

    // --- Reminders set by the caregiver (saved list) ---
    reminders_init();

    // --- Fall alert (detection runs in the accelerometer task) ---
    fall_alert_init(fall_urgent_notify);

    // --- Daily steps (saved total and goal; the sensor counts by itself) ---
    steps_init();

    // --- Processor power management (frequency scaling + light sleep) ---
    // Before WiFi starts. Does nothing unless enabled in menuconfig (vm_pm.h).
    vm_pm_init();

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
    xTaskCreate(task_power_management, "Power_Task", 4096, NULL, 6, NULL);
    xTaskCreate(task_display, "Display_Task", 6144, NULL, 5, NULL);   // more UI than before
    xTaskCreate(task_accelerometer, "Accel_Task", 6144, NULL, 5, NULL);   // + steps (NVS, localtime)
    // Mic_Task not started: placeholder (microphone broken), its 4 KB stack is
    // internal RAM that MQTT needs with Bluetooth on
    xTaskCreate(task_rtc, "RTC_Task", 4096, NULL, 5, NULL);
    xTaskCreate(task_telemetry, "Telemetry_Task", 8192, NULL, 4, NULL);
    xTaskCreate(task_ble_beacon, "BLE_Task", 3072, NULL, 4, NULL);   // proximity beacon for the phone
    xTaskCreate(task_ota, "OTA_Task", 10240, NULL, 3, NULL);

    ESP_LOGI(TAG, "RAM interna libre tras crear las tareas: %u bytes (bloque mayor %u).",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}
