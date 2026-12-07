#include "telemetry.h"

#include <math.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "mqtt_client.h"        // espressif/mqtt
#include "cJSON.h"              // espressif/cjson

#include "app_config.h"
#include "app_state.h"
#include "activity.h"
#include "activity_session.h"

static const char *TAG = "VitaMove_Telemetry";

#define MQTT_START_RETRY_MS     30000
#define BACKLOG_MSG_GAP_MS      1000         // pause between backlog messages
#define MIN_VALID_EPOCH_S       1704067200   // 2024-01-01: older = clock not set
#define SESSION_EVENTS_MAX      8            // per MQTT message

// ============================================================================
// TELEMETRY (Task 4): MQTT to ThingsBoard
//
// Every TELEMETRY_PERIOD_MS one message is sent with the format ThingsBoard
// accepts for several points at once:
//   [ {"ts":<ms>, "values":{activity window}}, ...,
//     {"ts":<now>, "values":{battery, status...}} ]
// Each activity window carries the time it was measured, so the charts show
// one point every ACTIVITY_WINDOW_MS even though data arrives every 30 s.
// Without connection the windows stay in RAM (activity.c) and go out later,
// with their original time, up to TELEMETRY_MAX_MSGS_PER_CYCLE per cycle.
//
// Activity sessions started on the watch (activity_session.c) are sent as
// events with their own time, before the windows:
//   {"activity_event":"start"|"stop", "activity_id", "activity_name",
//    "activity_session", and on stop "activity_duration_s",
//    "activity_end_reason" (user/max_time/no_response/reboot),
//    "activity_goal_reached"}
// Windows measured during a session also carry "activity_session".
// ============================================================================
static esp_mqtt_client_handle_t s_mqtt = NULL;
static vm_activity_window_t s_batch[TELEMETRY_BATCH_MAX];
static vm_session_event_t s_events[SESSION_EVENTS_MAX];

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
        .buffer.out_size = MQTT_OUT_BUFFER_SIZE,   // batches are bigger than the 1 KB default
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

// Wall clock in ms, only if it has been set (SNTP or RTC)
static bool epoch_now_ms(int64_t *out)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (tv.tv_sec < MIN_VALID_EPOCH_S) return false;
    *out = (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    return true;
}

// Rounds before cJSON prints it: a float printed as double would otherwise
// come out as 0.012000000104308128 and triple the message size.
static double rnd(double v, double scale)
{
    return round(v * scale) / scale;
}

// Latest status: battery, power, location...
static void add_status_values(cJSON *v)
{
    vm_state_t s = vm_state_get();

    cJSON_AddNumberToObject(v, "accel_x", s.accel_x);
    cJSON_AddNumberToObject(v, "accel_y", s.accel_y);
    cJSON_AddNumberToObject(v, "accel_z", s.accel_z);
    // Energy keys:
    //  - battery_valid / battery_state: always sent.
    //  - battery_pct / battery_remaining_min: app aliases, always sent, -1 = unknown.
    //    ThingsBoard keeps the latest value per key, so the sentinel prevents the
    //    app from showing an old value as current. Do NOT chart these keys.
    //  - battery: only valid readings -> use this key for history charts.
    //  - charging / usb_connected: whenever the PMU was read (state != unknown),
    //    even if the fuel gauge itself has no valid percentage.
    cJSON_AddBoolToObject(v, "battery_valid", s.battery_valid);
    cJSON_AddStringToObject(v, "battery_state", s.battery_state);
    cJSON_AddNumberToObject(v, "battery_remaining_min", s.battery_remaining_min);
    cJSON_AddNumberToObject(v, "battery_pct", s.battery_valid ? s.battery_pct : -1);
    if (s.battery_valid) {
        cJSON_AddNumberToObject(v, "battery", s.battery_pct);
        // "gauge" = AXP202 fuel gauge, "voltage" = approximate, from battery voltage
        cJSON_AddStringToObject(v, "battery_source", s.battery_from_voltage ? "voltage" : "gauge");
    }
    if (strcmp(s.battery_state, "unknown") != 0) {
        cJSON_AddBoolToObject(v, "charging", s.charging);
        cJSON_AddBoolToObject(v, "usb_connected", s.usb_connected);
    }
    if (s.gps_valid) {
        cJSON_AddNumberToObject(v, "latitude", s.lat);
        cJSON_AddNumberToObject(v, "longitude", s.lon);
    }
}

static void add_window_values(cJSON *v, const vm_activity_window_t *w)
{
    cJSON_AddNumberToObject(v, "activity_enmo_mg", rnd(w->enmo_mg, 10));    // 0.1 mg
    cJSON_AddNumberToObject(v, "activity_level", w->level);
    cJSON_AddNumberToObject(v, "accel_mag_sd_g", rnd(w->mag_sd_g, 1000));   // 0.001 g
    cJSON_AddNumberToObject(v, "accel_mag_max_g", rnd(w->mag_max_g, 1000));
    if (w->session_id) cJSON_AddNumberToObject(v, "activity_session", w->session_id);
}

static void add_event_values(cJSON *v, const vm_session_event_t *e)
{
    bool stop = (e->type == VM_SESSION_EVT_STOP);
    cJSON_AddStringToObject(v, "activity_event", stop ? "stop" : "start");
    cJSON_AddStringToObject(v, "activity_id", e->activity_id);
    cJSON_AddStringToObject(v, "activity_name", e->activity_name);
    cJSON_AddNumberToObject(v, "activity_session", e->session_id);
    if (stop) {
        cJSON_AddNumberToObject(v, "activity_duration_s", e->duration_s);
        cJSON_AddStringToObject(v, "activity_end_reason", activity_session_reason_name(e->reason));
        cJSON_AddBoolToObject(v, "activity_goal_reached", e->goal_reached);
    }
}

// Appends {"ts":..., "values":{...}} to arr; false if out of memory
static cJSON *add_point(cJSON *arr, int64_t ts)
{
    cJSON *item = cJSON_CreateObject();
    cJSON *vals = cJSON_CreateObject();
    if (!item || !vals) { cJSON_Delete(item); cJSON_Delete(vals); return NULL; }
    cJSON_AddNumberToObject(item, "ts", (double)ts);
    cJSON_AddItemToObject(item, "values", vals);
    cJSON_AddItemToArray(arr, item);
    return vals;
}

// Batch of activity windows (+ status if requested), with timestamps.
// esp_timer times are turned into wall-clock time here, at send time, so
// windows measured before the clock was set still get the right time.
// Caller must release result with free().
static char *build_batch_json(const vm_activity_window_t *w, size_t n,
                              bool with_status, int64_t epoch_now, int64_t uptime_now)
{
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return NULL;

    for (size_t i = 0; i < n; i++) {
        cJSON *vals = add_point(arr, epoch_now - (uptime_now - w[i].t_start_ms));
        if (!vals) { cJSON_Delete(arr); return NULL; }
        add_window_values(vals, &w[i]);
    }
    if (with_status) {
        cJSON *vals = add_point(arr, epoch_now);
        if (!vals) { cJSON_Delete(arr); return NULL; }
        add_status_values(vals);
    }
    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return out;
}

static char *build_events_json(const vm_session_event_t *e, size_t n,
                               int64_t epoch_now, int64_t uptime_now)
{
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return NULL;
    for (size_t i = 0; i < n; i++) {
        cJSON *vals = add_point(arr, epoch_now - (uptime_now - e[i].t_ms));
        if (!vals) { cJSON_Delete(arr); return NULL; }
        add_event_values(vals, &e[i]);
    }
    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return out;
}

// Status only, without "ts" (ThingsBoard uses arrival time). Used while the
// watch clock is not set yet.
static char *build_status_json(void)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    add_status_values(root);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

static bool publish_json(const char *json)
{
    int id = esp_mqtt_client_publish(s_mqtt, TELEMETRY_TOPIC, json, 0, 1, 0);
    if (id < 0) {
        ESP_LOGW(TAG, "MQTT: fallo al publicar (%d).", id);
        return false;
    }
    return true;
}

// Session start/stop events; they stay queued if publishing fails
static void send_session_events(int64_t epoch_now)
{
    size_t n = activity_session_peek_events(s_events, SESSION_EVENTS_MAX);
    if (n == 0) return;
    char *json = build_events_json(s_events, n, epoch_now, esp_timer_get_time() / 1000);
    if (!json) {
        ESP_LOGE(TAG, "Sin memoria para los eventos de actividad.");
        return;
    }
    if (publish_json(json)) activity_session_commit_events(s_events[n - 1].seq);
    free(json);
}

// One cycle with connection: session events, status + pending windows.
static void send_cycle(void)
{
    int64_t epoch_now;
    if (!epoch_now_ms(&epoch_now)) {
        // Without the time the windows can't be timestamped: they stay in RAM
        // and go out as soon as SNTP/RTC sets the clock.
        char *json = build_status_json();
        if (json) { publish_json(json); free(json); }
        ESP_LOGW(TAG, "Reloj sin hora: %u ventanas de actividad esperando.",
                 (unsigned)activity_pending());
        return;
    }

    send_session_events(epoch_now);

    for (int msg = 0; msg < TELEMETRY_MAX_MSGS_PER_CYCLE; msg++) {
        if (msg > 0) {
            if (activity_pending() == 0) break;
            vTaskDelay(pdMS_TO_TICKS(BACKLOG_MSG_GAP_MS));
            if (!(xEventGroupGetBits(g_events) & MQTT_CONNECTED_BIT)) break;
            epoch_now_ms(&epoch_now);
        }
        int64_t uptime_now = esp_timer_get_time() / 1000;
        size_t n = activity_peek(s_batch, TELEMETRY_BATCH_MAX);
        bool with_status = (msg == 0);   // status once per cycle is enough

        char *json = build_batch_json(s_batch, n, with_status, epoch_now, uptime_now);
        if (!json) {
            ESP_LOGE(TAG, "Sin memoria para el JSON de telemetría.");
            break;
        }
        bool ok = publish_json(json);
        free(json);
        if (!ok) break;                          // windows stay for the next cycle
        if (n > 0) activity_commit(s_batch[n - 1].seq);
    }

    size_t left = activity_pending();
    if (left > 0) {
        ESP_LOGI(TAG, "Quedan %u ventanas de actividad por enviar.", (unsigned)left);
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

    bool was_online = true;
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

        if (online) {
            send_cycle();
        } else if (was_online) {
            // Logged once per outage. Activity and session events are kept in
            // RAM; the status snapshot is not, the next one replaces it.
            ESP_LOGW(TAG, "Sin conexión: la actividad se guarda en RAM hasta reconectar.");
        }
        was_online = online;

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(TELEMETRY_PERIOD_MS));
    }
}
