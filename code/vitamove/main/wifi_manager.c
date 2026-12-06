#include "wifi_manager.h"

#include <string.h>
#include <stdlib.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"

#include "app_config.h"
#include "app_state.h"
#include "rtc.h"

static const char *TAG = "VitaMove_WiFi";

// ============================================================================
// CONFIGURACIÓN (app_config.h es la única fuente de credenciales)
// ============================================================================
#if !defined(WIFI_SSID_HOME) || !defined(WIFI_PASS_HOME) || \
    !defined(WIFI_SSID_HOTSPOT) || !defined(WIFI_PASS_HOTSPOT)
  #error "Define WIFI_SSID_HOME/WIFI_PASS_HOME y WIFI_SSID_HOTSPOT/WIFI_PASS_HOTSPOT en app_config.h"
#endif

#ifndef WIFI_RETRIES_PER_NET
  #define WIFI_RETRIES_PER_NET  3
#endif

#define RECONNECT_DELAY_US      (3000ULL * 1000ULL) // 3 segundos entre intentos

typedef struct {
    const char *ssid;
    const char *pass;
} wifi_candidate_t;

// Lista ordenada por prioridad (0 = máxima prioridad): 1º hogar, 2º hotspot del móvil
static const wifi_candidate_t s_networks[] = {
    { WIFI_SSID_HOME,    WIFI_PASS_HOME    },
    { WIFI_SSID_HOTSPOT, WIFI_PASS_HOTSPOT },
};

#define NUM_NETWORKS (sizeof(s_networks) / sizeof(s_networks[0]))

// s_current_net_idx / s_retry_count are touched from the event loop task, the
// esp_timer task and callers of wifi_force_reconnect(): protect with a spinlock
static portMUX_TYPE       s_lock            = portMUX_INITIALIZER_UNLOCKED;
static size_t             s_current_net_idx = 0;
static int                s_retry_count     = 0;
static esp_timer_handle_t s_reconnect_timer = NULL;
static bool               s_sntp_started    = false;

// ============================================================================
// HELPERS INTERNOS
// ============================================================================

static bool is_valid_ssid(const char *ssid)
{
    if (!ssid || ssid[0] == '\0') {
        return false;
    }
    // Ignorar credenciales de ejemplo sin configurar
    if (strncmp(ssid, "TU_WIFI", 7) == 0 ||
        strncmp(ssid, "TU_HOTSPOT", 10) == 0 ||
        strcmp(ssid, "PLACEHOLDER") == 0 ||
        strcmp(ssid, "SSID_1") == 0 ||
        strcmp(ssid, "SSID_2") == 0 ||
        strcmp(ssid, "YOUR_SSID") == 0) {
        return false;
    }
    return true;
}

static int find_next_valid_network(size_t start_idx)
{
    for (size_t offset = 0; offset < NUM_NETWORKS; offset++) {
        size_t idx = (start_idx + offset) % NUM_NETWORKS;
        if (is_valid_ssid(s_networks[idx].ssid)) {
            return (int)idx;
        }
    }
    return -1;
}

static esp_err_t apply_network_config(size_t idx, int attempt)
{
    wifi_config_t wifi_cfg = { 0 };
    strlcpy((char *)wifi_cfg.sta.ssid, s_networks[idx].ssid, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, s_networks[idx].pass ? s_networks[idx].pass : "",
            sizeof(wifi_cfg.sta.password));

    wifi_cfg.sta.threshold.authmode = (s_networks[idx].pass && s_networks[idx].pass[0] != '\0')
                                      ? WIFI_AUTH_WPA2_PSK
                                      : WIFI_AUTH_OPEN;
    wifi_cfg.sta.pmf_cfg.capable  = true;
    wifi_cfg.sta.pmf_cfg.required = false;

    ESP_LOGI(TAG, "Intentando conectar a red [%u]: '%s' (intento %d/%d)...",
             (unsigned)idx, s_networks[idx].ssid, attempt + 1, WIFI_RETRIES_PER_NET);

    return esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg);
}

// Selects a valid network starting at start_idx, applies it and connects
static void connect_from(size_t start_idx, bool reset_retries)
{
    int valid_idx = find_next_valid_network(start_idx);
    if (valid_idx < 0) {
        ESP_LOGW(TAG, "No hay redes WiFi válidas configuradas (revisa WIFI_SSID_HOME/HOTSPOT en app_config.h).");
        return;
    }

    int attempt;
    portENTER_CRITICAL(&s_lock);
    s_current_net_idx = (size_t)valid_idx;
    if (reset_retries) s_retry_count = 0;
    attempt = s_retry_count;
    portEXIT_CRITICAL(&s_lock);

    if (apply_network_config((size_t)valid_idx, attempt) == ESP_OK) {
        esp_wifi_connect();
    }
}

// ============================================================================
// SINCRONIZACIÓN HORARIA SNTP + RTC PCF8563
// ============================================================================

static void time_sync_notification_cb(struct timeval *tv)
{
    (void)tv;

    setenv("TZ", TZ_SPAIN, 1);
    tzset();

    time_t now = 0;
    struct tm timeinfo = { 0 };
    time(&now);
    localtime_r(&now, &timeinfo);

    if (timeinfo.tm_year + 1900 >= 2025) {
        // rtc_set_time also updates the shared state; if the RTC is not ready
        // yet, task_rtc copies the (now valid) system time to it later.
        if (rtc_set_time(&timeinfo) == ESP_OK) {
            ESP_LOGI(TAG, "Hora SNTP sincronizada con RTC (España): %02d/%02d/%04d %02d:%02d:%02d",
                     timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900,
                     timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
        } else {
            vm_state_set_time(&timeinfo);
            ESP_LOGW(TAG, "Hora SNTP obtenida; el RTC PCF8563 se actualizará cuando esté listo.");
        }
    }
}

static void start_sntp_sync(void)
{
    setenv("TZ", TZ_SPAIN, 1);
    tzset();

    if (s_sntp_started || esp_sntp_enabled()) {
        esp_sntp_restart();
        return;
    }

    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_setservername(1, "hora.roa.es");
    esp_sntp_set_time_sync_notification_cb(time_sync_notification_cb);
    esp_sntp_init();
    s_sntp_started = true;

    ESP_LOGI(TAG, "Cliente SNTP iniciado (zona horaria: %s).", TZ_SPAIN);
}

// ============================================================================
// TEMPORIZADOR Y MANEJADORES DE EVENTOS WIFI / IP
// ============================================================================

static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    size_t idx;
    portENTER_CRITICAL(&s_lock);
    idx = s_current_net_idx;
    portEXIT_CRITICAL(&s_lock);
    connect_from(idx, false);
}

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        connect_from(0, true);

    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *disc = (wifi_event_sta_disconnected_t *)event_data;
        ESP_LOGW(TAG, "Desconectado de WiFi (motivo=%d).", disc ? (int)disc->reason : -1);

        if (g_events) {
            xEventGroupClearBits(g_events, WIFI_CONNECTED_BIT);
        }
        vm_state_set_wifi(false, NULL, 0);

        // After WIFI_RETRIES_PER_NET failures, move to the next network
        portENTER_CRITICAL(&s_lock);
        s_retry_count++;
        bool next_net = s_retry_count >= WIFI_RETRIES_PER_NET;
        if (next_net) {
            s_retry_count = 0;
            s_current_net_idx = (s_current_net_idx + 1) % NUM_NETWORKS;
        }
        portEXIT_CRITICAL(&s_lock);

        if (s_reconnect_timer) {
            esp_timer_stop(s_reconnect_timer);
            esp_timer_start_once(s_reconnect_timer, RECONNECT_DELAY_US);
        }

    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "IP obtenida: " IPSTR, IP2STR(&event->ip_info.ip));

        size_t idx;
        portENTER_CRITICAL(&s_lock);
        s_retry_count = 0;
        idx = s_current_net_idx;
        portEXIT_CRITICAL(&s_lock);

        wifi_ap_record_t ap_info = { 0 };
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            vm_state_set_wifi(true, (const char *)ap_info.ssid, ap_info.rssi);
            ESP_LOGI(TAG, "Conectado a '%s' (RSSI: %d dBm).", ap_info.ssid, ap_info.rssi);
        } else {
            vm_state_set_wifi(true, s_networks[idx].ssid, 0);
        }

        if (g_events) {
            xEventGroupSetBits(g_events, WIFI_CONNECTED_BIT);
        }

        start_sntp_sync();
    }
}

// ============================================================================
// API PÚBLICA
// ============================================================================

esp_err_t wifi_init(void)
{
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        return err;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = &reconnect_timer_cb,
        .name     = "wifi_reconn",
    };
    err = esp_timer_create(&timer_args, &s_reconnect_timer);
    if (err != ESP_OK) {
        return err;
    }

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM)); // Ahorro energético en reloj
    return esp_wifi_start();
}

bool wifi_is_connected(void)
{
    if (!g_events) {
        return false;
    }
    return (xEventGroupGetBits(g_events) & WIFI_CONNECTED_BIT) != 0;
}

void wifi_force_reconnect(void)
{
    portENTER_CRITICAL(&s_lock);
    s_current_net_idx = 0;
    s_retry_count = -1;   // the disconnect event increments it back to 0
    portEXIT_CRITICAL(&s_lock);
    esp_wifi_disconnect();
}
