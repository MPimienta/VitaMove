#include "telemetry.h"

#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "mqtt_client.h"        // espressif/mqtt
#include "cJSON.h"              // espressif/cjson

#include "app_config.h"
#include "app_state.h"

static const char *TAG = "VitaMove_Telemetry";

#define MQTT_START_RETRY_MS     30000

// ============================================================================
// TELEMETRY (Task 4): MQTT to ThingsBoard
// ============================================================================
static esp_mqtt_client_handle_t s_mqtt = NULL;

static void mqtt_event_handler(void *args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT conectado a ThingsBoard.");
        xEventGroupSetBits(g_events, MQTT_CONNECTED_BIT);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT desconectado.");
        xEventGroupClearBits(g_events, MQTT_CONNECTED_BIT);
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT error.");
        break;
    default:
        break;
    }
}

static esp_err_t mqtt_start(void)
{
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = THINGSBOARD_URI,
        .broker.address.port = THINGSBOARD_PORT,
        .credentials.username = ACCESS_TOKEN,
    };
    s_mqtt = esp_mqtt_client_init(&cfg);
    if (!s_mqtt) return ESP_FAIL;

    esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_err_t err = esp_mqtt_client_start(s_mqtt);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(s_mqtt);   // clean up so the next attempt starts fresh
        s_mqtt = NULL;
    }
    return err;
}

// Caller must release result with free()
static char *build_telemetry_json(void)
{
    vm_state_t s = vm_state_get();
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;

    cJSON_AddNumberToObject(root, "accel_x", s.accel_x);
    cJSON_AddNumberToObject(root, "accel_y", s.accel_y);
    cJSON_AddNumberToObject(root, "accel_z", s.accel_z);
    // Energy keys:
    //  - battery_valid / battery_state: always sent.
    //  - battery_pct / battery_remaining_min: app aliases, always sent, -1 = unknown.
    //    ThingsBoard keeps the latest value per key, so the sentinel prevents the
    //    app from showing an old value as current. Do NOT chart these keys.
    //  - battery: only valid readings -> use this key for history charts.
    //  - charging / usb_connected: whenever the PMU was read (state != unknown),
    //    even if the fuel gauge itself has no valid percentage.
    cJSON_AddBoolToObject(root, "battery_valid", s.battery_valid);
    cJSON_AddStringToObject(root, "battery_state", s.battery_state);
    cJSON_AddNumberToObject(root, "battery_remaining_min", s.battery_remaining_min);
    cJSON_AddNumberToObject(root, "battery_pct", s.battery_valid ? s.battery_pct : -1);
    if (s.battery_valid) {
        cJSON_AddNumberToObject(root, "battery", s.battery_pct);
        // "gauge" = AXP202 fuel gauge, "voltage" = approximate, from battery voltage
        cJSON_AddStringToObject(root, "battery_source", s.battery_from_voltage ? "voltage" : "gauge");
    }
    if (strcmp(s.battery_state, "unknown") != 0) {
        cJSON_AddBoolToObject(root, "charging", s.charging);
        cJSON_AddBoolToObject(root, "usb_connected", s.usb_connected);
    }
    if (s.gps_valid) {
        cJSON_AddNumberToObject(root, "latitude", s.lat);
        cJSON_AddNumberToObject(root, "longitude", s.lon);
    }
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static void publish_json(const char *json)
{
    if (esp_mqtt_client_publish(s_mqtt, TELEMETRY_TOPIC, json, 0, 1, 0) < 0) {
        ESP_LOGW(TAG, "MQTT: fallo al publicar.");
    }
}

void task_telemetry(void *pvParameters)
{
    // Wait for WiFi and start MQTT (once started, the client reconnects on its own).
    // A failed start is retried instead of ending the task for good.
    while (1) {
        xEventGroupWaitBits(g_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
        if (mqtt_start() == ESP_OK) break;
        ESP_LOGE(TAG, "No se pudo arrancar el cliente MQTT; reintento en %d s.",
                 MQTT_START_RETRY_MS / 1000);
        vTaskDelay(pdMS_TO_TICKS(MQTT_START_RETRY_MS));
    }

    TickType_t last_wake = xTaskGetTickCount();
    while (1) {
        bool online = (xEventGroupGetBits(g_events) & MQTT_CONNECTED_BIT) != 0;

        // TODO: Comandos de voz pendientes
        vm_command_t cmd;
        while (xQueueReceive(g_cmd_queue, &cmd, 0) == pdTRUE) {
            if (online) {
                cJSON *c = cJSON_CreateObject();
                cJSON_AddStringToObject(c, "command", cmd.cmd);
                char *json = cJSON_PrintUnformatted(c);
                cJSON_Delete(c);
                if (json) { publish_json(json); free(json); }
            } else {
                ESP_LOGW(TAG, "Sin conexión: comando '%s' pendiente de guardar (TODO store&forward)", cmd.cmd);
            }
        }

        // Telemetría periódica
        char *json = build_telemetry_json();
        if (json) {
            if (online) {
                publish_json(json);
            } else {
                // TODO (Task 4): guardar en SPIFFS/LittleFS y reenviar al reconectar
                ESP_LOGW(TAG, "Sin conexión: telemetría descartada (TODO store&forward)");
            }
            free(json);
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
    }
}
