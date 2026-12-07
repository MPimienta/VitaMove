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

static const char *TAG = "VitaMove_Telemetry";

#define MQTT_START_RETRY_MS     30000
#define BACKLOG_MSG_GAP_MS      1000         // pause between backlog messages
#define MIN_VALID_EPOCH_S       1704067200   // 2024-01-01: older = clock not set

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
// Voice commands do not wait for the cycle: voice_dispatch() sets
// CMD_PENDING_BIT and this task sends them right away. Without connection
// they are kept in RAM (s_cmds, HELP first) and sent, with the time they
// were said, as soon as MQTT is back. They are lost on reboot.
// ============================================================================
static esp_mqtt_client_handle_t s_mqtt = NULL;
static vm_activity_window_t s_batch[TELEMETRY_BATCH_MAX];

static vm_command_t s_cmds[TELEMETRY_CMD_PENDING_MAX];   // urgent ones first
static size_t s_cmd_count = 0;

static void mqtt_event_handler(void *args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT conectado a ThingsBoard.");
        xEventGroupSetBits(g_events, MQTT_CONNECTED_BIT);
        // Wake the task so commands kept while offline go out now
        xEventGroupSetBits(g_events, CMD_PENDING_BIT);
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

static bool mqtt_online(void)
{
    return s_mqtt != NULL && (xEventGroupGetBits(g_events) & MQTT_CONNECTED_BIT) != 0;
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

static bool publish_json(const char *json)
{
    int id = esp_mqtt_client_publish(s_mqtt, TELEMETRY_TOPIC, json, 0, 1, 0);
    if (id < 0) {
        ESP_LOGW(TAG, "MQTT: fallo al publicar (%d).", id);
        return false;
    }
    return true;
}

// ============================================================================
// VOICE COMMANDS (store & forward)
// ============================================================================

static void cmd_remove(size_t i)
{
    memmove(&s_cmds[i], &s_cmds[i + 1], (s_cmd_count - i - 1) * sizeof(s_cmds[0]));
    s_cmd_count--;
}

// Keeps a command until it is published. Urgent ones go after other urgent
// ones but before normal ones. When full, a normal command is dropped first;
// an SOS is only dropped to make room for a newer SOS.
static void cmd_store(const vm_command_t *c)
{
    if (s_cmd_count == TELEMETRY_CMD_PENDING_MAX) {
        size_t victim = s_cmd_count;
        for (size_t i = 0; i < s_cmd_count; i++) {
            if (!s_cmds[i].urgent) { victim = i; break; }
        }
        if (victim == s_cmd_count) {                 // all pending are urgent
            if (!c->urgent) {
                ESP_LOGW(TAG, "Comandos pendientes llenos de avisos SOS: se descarta '%s'.", c->cmd);
                return;
            }
            victim = 0;                              // oldest SOS
        }
        ESP_LOGW(TAG, "Comandos pendientes llenos: se descarta '%s'.", s_cmds[victim].cmd);
        cmd_remove(victim);
    }

    size_t pos = s_cmd_count;
    if (c->urgent) {
        pos = 0;
        while (pos < s_cmd_count && s_cmds[pos].urgent) pos++;
    }
    memmove(&s_cmds[pos + 1], &s_cmds[pos], (s_cmd_count - pos) * sizeof(s_cmds[0]));
    s_cmds[pos] = *c;
    s_cmd_count++;
}

// Moves everything from the FreeRTOS queue (small, shared with the mic task)
// to the local store, so the queue never fills while offline.
static void cmd_drain_queue(void)
{
    vm_command_t c;
    while (xQueueReceive(g_cmd_queue, &c, 0) == pdTRUE) {
        cmd_store(&c);
        if (!mqtt_online()) {
            ESP_LOGW(TAG, "Sin conexión: comando '%s' guardado, se enviará al reconectar.", c.cmd);
        }
    }
}

// {"ts":<when it was said>, "values":{"command":"help"}}, or without "ts"
// if the clock is not set (ThingsBoard then uses arrival time).
static char *build_command_json(const vm_command_t *c)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;

    int64_t epoch_now;
    if (epoch_now_ms(&epoch_now)) {
        int64_t ts = epoch_now - (esp_timer_get_time() / 1000 - c->uptime_ms);
        cJSON *vals = cJSON_CreateObject();
        if (!vals) { cJSON_Delete(root); return NULL; }
        cJSON_AddNumberToObject(root, "ts", (double)ts);
        cJSON_AddStringToObject(vals, "command", c->cmd);
        cJSON_AddItemToObject(root, "values", vals);
    } else {
        cJSON_AddStringToObject(root, "command", c->cmd);
    }
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return out;
}

// Publishes pending commands in order; stops at the first failure so nothing
// is removed until it has been handed to MQTT.
static void cmd_flush(void)
{
    while (s_cmd_count > 0 && mqtt_online()) {
        char *json = build_command_json(&s_cmds[0]);
        if (!json) {
            ESP_LOGE(TAG, "Sin memoria para el JSON del comando.");
            return;
        }
        bool ok = publish_json(json);
        free(json);
        if (!ok) return;                             // stays for the next try
        ESP_LOGI(TAG, "Comando '%s' enviado.", s_cmds[0].cmd);
        cmd_remove(0);
    }
}

static void handle_commands(void)
{
    xEventGroupClearBits(g_events, CMD_PENDING_BIT);   // before draining: no lost wake-up
    cmd_drain_queue();
    cmd_flush();
}

// ============================================================================
// PERIODIC TELEMETRY
// ============================================================================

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
        cJSON *item = cJSON_CreateObject();
        cJSON *vals = cJSON_CreateObject();
        if (!item || !vals) { cJSON_Delete(item); cJSON_Delete(vals); cJSON_Delete(arr); return NULL; }
        int64_t ts = epoch_now - (uptime_now - w[i].t_start_ms);
        cJSON_AddNumberToObject(item, "ts", (double)ts);
        add_window_values(vals, &w[i]);
        cJSON_AddItemToObject(item, "values", vals);
        cJSON_AddItemToArray(arr, item);
    }
    if (with_status) {
        cJSON *item = cJSON_CreateObject();
        cJSON *vals = cJSON_CreateObject();
        if (!item || !vals) { cJSON_Delete(item); cJSON_Delete(vals); cJSON_Delete(arr); return NULL; }
        cJSON_AddNumberToObject(item, "ts", (double)epoch_now);
        add_status_values(vals);
        cJSON_AddItemToObject(item, "values", vals);
        cJSON_AddItemToArray(arr, item);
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

// One cycle with connection: status + pending windows.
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

    for (int msg = 0; msg < TELEMETRY_MAX_MSGS_PER_CYCLE; msg++) {
        if (msg > 0) {
            if (activity_pending() == 0) break;
            vTaskDelay(pdMS_TO_TICKS(BACKLOG_MSG_GAP_MS));
            // A backlog can take several seconds: don't make an SOS wait for it
            handle_commands();
            if (!mqtt_online()) break;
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
    // Commands said meanwhile are moved to the local store so the queue
    // never fills up (voice_dispatch would otherwise reject an SOS).
    while (1) {
        EventBits_t bits = xEventGroupWaitBits(g_events, WIFI_CONNECTED_BIT | CMD_PENDING_BIT,
                                               pdFALSE, pdFALSE, portMAX_DELAY);
        xEventGroupClearBits(g_events, CMD_PENDING_BIT);
        cmd_drain_queue();
        if (!(bits & WIFI_CONNECTED_BIT)) continue;

        if (mqtt_start() == ESP_OK) break;
        ESP_LOGE(TAG, "No se pudo arrancar el cliente MQTT; reintento en %d s.",
                 MQTT_START_RETRY_MS / 1000);
        vTaskDelay(pdMS_TO_TICKS(MQTT_START_RETRY_MS));
    }

    const TickType_t period = pdMS_TO_TICKS(TELEMETRY_PERIOD_MS);
    TickType_t next_cycle = xTaskGetTickCount();     // first cycle right away
    bool was_online = true;

    while (1) {
        handle_commands();

        // Periodic part, when due (signed difference: safe across tick wrap)
        if ((int32_t)(xTaskGetTickCount() - next_cycle) >= 0) {
            bool online = mqtt_online();
            if (online) {
                send_cycle();
            } else if (was_online) {
                // Logged once per outage. Activity is kept in RAM (about 1 h);
                // the status snapshot is not, the next one replaces it.
                ESP_LOGW(TAG, "Sin conexión: la actividad se guarda en RAM hasta reconectar.");
            }
            was_online = online;
            next_cycle += period;
        }

        // Sleep until the next cycle or until a command arrives
        TickType_t now = xTaskGetTickCount();
        TickType_t wait = ((int32_t)(next_cycle - now) > 0) ? (TickType_t)(next_cycle - now) : 0;
        xEventGroupWaitBits(g_events, CMD_PENDING_BIT, pdFALSE, pdFALSE, wait);
    }
}
