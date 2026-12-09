#include "wifi_manager.h"
#include "wifi_portal.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "nvs.h"

#include "app_config.h"
#include "app_state.h"
#include "rtc.h"

static const char *TAG = "VitaMove_WiFi";

// ============================================================================
// CONFIGURACIÓN
// Order of networks: 1º the one saved from the phone (NVS), 2º WIFI_SSID_HOME,
// 3º WIFI_SSID_HOTSPOT. If none connects, the watch opens its own network
// "VitaMove-XXXX" with a setup page instead of retrying forever.
//
// No passwords in the source: the two preset networks are optional and only
// come from secrets.h, a git-ignored local file (see secrets.example.h).
// ============================================================================
#if defined(__has_include)
  #if __has_include("secrets.h")
    #include "secrets.h"
  #endif
#endif

#ifndef WIFI_SSID_HOME
  #define WIFI_SSID_HOME        ""      // empty = not used
  #define WIFI_PASS_HOME        ""
#endif
#ifndef WIFI_SSID_HOTSPOT
  #define WIFI_SSID_HOTSPOT     ""
  #define WIFI_PASS_HOTSPOT     ""
#endif

#ifndef WIFI_RETRIES_PER_NET
  #define WIFI_RETRIES_PER_NET  3
#endif

// Setup mode closes after this long with nobody connected to it, and the watch
// tries the known networks again (e.g. the home router was only off for a while)
#ifndef WIFI_PORTAL_IDLE_TIMEOUT_MS
  #define WIFI_PORTAL_IDLE_TIMEOUT_MS   (10 * 60 * 1000)
#endif

// WiFi power save (app_config.h). Connected to a router, the radio sleeps
// between beacons:
//  - WIFI_POWER_SAVE_MAX 1: WIFI_PS_MAX_MODEM, wakes every WIFI_LISTEN_INTERVAL
//    beacons (3 x 102.4 ms ≈ 0.3 s with a usual router). Least power; data
//    from ThingsBoard can arrive up to that much later. What the watch sends
//    (falls, events) goes out at once either way.
//  - 0: WIFI_PS_MIN_MODEM, wakes at every DTIM beacon (the router decides).
// In setup mode (own network for the phone) power save is off: the access
// point must stay awake for the phone.
#ifndef WIFI_POWER_SAVE_MAX
  #define WIFI_POWER_SAVE_MAX   1
#endif
#ifndef WIFI_LISTEN_INTERVAL
  #define WIFI_LISTEN_INTERVAL  3
#endif
#define WIFI_PS_CONNECTED       (WIFI_POWER_SAVE_MAX ? WIFI_PS_MAX_MODEM : WIFI_PS_MIN_MODEM)

#define RECONNECT_DELAY_US      (3000ULL * 1000ULL)     // 3 s between attempts
#define PORTAL_CHECK_PERIOD_US  (30ULL * 1000ULL * 1000ULL)
#define APPLY_DELAY_MS          1500                    // let the "saved" page reach the phone
#define MAX_NETWORKS            3
#define AP_MAX_CLIENTS          2

#define NVS_NAMESPACE           "wifi_cfg"
#define NVS_KEY_SSID            "ssid"
#define NVS_KEY_PASS            "pass"

typedef struct {
    char ssid[33];
    char pass[65];
    bool saved;             // came from the phone (NVS)
} wifi_candidate_t;

typedef enum {
    CMD_START,              // first connection after esp_wifi_start()
    CMD_RETRY,              // reconnect timer expired
    CMD_PORTAL_CHECK,       // periodic: close an idle setup portal
    CMD_APPLY,              // credentials received from the phone
    CMD_OPEN_PORTAL,        // wifi_open_setup_portal()
    CMD_FORCE,              // wifi_force_reconnect()
} wifi_cmd_t;

// All connection state below is owned by the wifi_mgr task; the event handler
// only touches the counters under s_lock and posts commands.
static portMUX_TYPE       s_lock            = portMUX_INITIALIZER_UNLOCKED;
static wifi_candidate_t   s_networks[MAX_NETWORKS];
static size_t             s_num_networks    = 0;
static size_t             s_current_net_idx = 0;
static int                s_retry_count     = 0;
static size_t             s_nets_tried      = 0;    // networks that used up their retries
static bool               s_just_saved      = false; // trying credentials just entered
static volatile bool      s_portal_active   = false;
static volatile int       s_portal_clients  = 0;
static volatile int64_t   s_portal_activity_us = 0;
static bool               s_sta_started     = false;
static bool               s_sntp_started    = false;

static QueueHandle_t      s_cmd_q           = NULL;
static esp_timer_handle_t s_reconnect_timer = NULL;
static esp_timer_handle_t s_portal_timer    = NULL;
static esp_netif_t       *s_ap_netif        = NULL;

static char s_ap_ssid[33];
static char s_ap_pass[16];
static char s_pending_ssid[33];
static char s_pending_pass[65];

static void post_cmd(wifi_cmd_t cmd)
{
    if (s_cmd_q) {
        uint8_t c = (uint8_t)cmd;
        xQueueSend(s_cmd_q, &c, 0);
    }
}

// ============================================================================
// CREDENCIALES GUARDADAS (NVS)
// ============================================================================
static bool nvs_load_credentials(char *ssid, size_t ssid_len, char *pass, size_t pass_len)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sl = ssid_len, pl = pass_len;
    bool ok = nvs_get_str(h, NVS_KEY_SSID, ssid, &sl) == ESP_OK && ssid[0] != '\0';
    if (ok && nvs_get_str(h, NVS_KEY_PASS, pass, &pl) != ESP_OK) pass[0] = '\0';
    nvs_close(h);
    return ok;
}

static esp_err_t nvs_save_credentials(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, NVS_KEY_SSID, ssid);
    if (err == ESP_OK) err = nvs_set_str(h, NVS_KEY_PASS, pass);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

// ============================================================================
// LISTA DE REDES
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

static void add_network(const char *ssid, const char *pass, bool saved)
{
    if (s_num_networks >= MAX_NETWORKS || !is_valid_ssid(ssid)) return;
    for (size_t i = 0; i < s_num_networks; i++) {
        if (strcmp(s_networks[i].ssid, ssid) == 0) return;     // no duplicates
    }
    wifi_candidate_t *n = &s_networks[s_num_networks++];
    strlcpy(n->ssid, ssid, sizeof(n->ssid));
    strlcpy(n->pass, pass ? pass : "", sizeof(n->pass));
    n->saved = saved;
}

static void build_network_list(void)
{
    char ssid[33] = { 0 }, pass[65] = { 0 };
    s_num_networks = 0;
    if (nvs_load_credentials(ssid, sizeof(ssid), pass, sizeof(pass))) {
        add_network(ssid, pass, true);
    }
    add_network(WIFI_SSID_HOME, WIFI_PASS_HOME, false);
    add_network(WIFI_SSID_HOTSPOT, WIFI_PASS_HOTSPOT, false);
    ESP_LOGI(TAG, "%u red(es) WiFi conocida(s)%s.", (unsigned)s_num_networks,
             (s_num_networks > 0 && s_networks[0].saved) ? " (incluye la guardada desde el móvil)" : "");
}

// ============================================================================
// CONEXIÓN COMO ESTACIÓN
// ============================================================================
static void connect_current(void)
{
    size_t idx;
    int attempt;
    portENTER_CRITICAL(&s_lock);
    idx = s_current_net_idx;
    attempt = s_retry_count;
    portEXIT_CRITICAL(&s_lock);
    if (idx >= s_num_networks) return;

    const wifi_candidate_t *n = &s_networks[idx];
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, n->ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, n->pass, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = n->pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable  = true;
    cfg.sta.pmf_cfg.required = false;
    // Told to the router when joining: how many beacons the watch may sleep
    // through (it keeps our data for that long). Used by WIFI_PS_MAX_MODEM.
    cfg.sta.listen_interval = WIFI_LISTEN_INTERVAL;

    ESP_LOGI(TAG, "Intentando conectar a red [%u]: '%s' (intento %d/%d)...",
             (unsigned)idx, n->ssid, attempt + 1, WIFI_RETRIES_PER_NET);
    if (esp_wifi_set_config(WIFI_IF_STA, &cfg) == ESP_OK) {
        esp_wifi_connect();
    }
}

static void start_cycle(void)
{
    portENTER_CRITICAL(&s_lock);
    s_current_net_idx = 0;
    s_retry_count = 0;
    s_nets_tried = 0;
    portEXIT_CRITICAL(&s_lock);
    connect_current();
}

// ============================================================================
// MODO CONFIGURACIÓN (punto de acceso + portal)
// ============================================================================
static void on_portal_submit(const char *ssid, const char *pass)
{
    // HTTP task: copy and defer; the manager task applies them after a delay
    portENTER_CRITICAL(&s_lock);
    strlcpy(s_pending_ssid, ssid, sizeof(s_pending_ssid));
    strlcpy(s_pending_pass, pass, sizeof(s_pending_pass));
    portEXIT_CRITICAL(&s_lock);
    post_cmd(CMD_APPLY);
}

static void start_portal(const char *notice)
{
    if (s_portal_active) return;

    s_portal_active = true;             // from now on, disconnects don't schedule retries
    esp_timer_stop(s_reconnect_timer);
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));     // let the STA side go idle before scanning

    if (!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();

    wifi_config_t ap = { 0 };
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(s_ap_ssid);
    strlcpy((char *)ap.ap.password, s_ap_pass, sizeof(ap.ap.password));
    ap.ap.channel = 1;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = AP_MAX_CLIENTS;

    esp_wifi_set_ps(WIFI_PS_NONE);      // the access point must stay awake for the phone
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (err == ESP_OK) err = wifi_portal_start(on_portal_submit, notice);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo abrir el modo configuración (%s). Se reintenta la conexión.",
                 esp_err_to_name(err));
        wifi_portal_stop();
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_ps(WIFI_PS_CONNECTED);
        s_portal_active = false;
        esp_timer_start_once(s_reconnect_timer, RECONNECT_DELAY_US);
        return;
    }

    s_portal_clients = 0;
    s_portal_activity_us = esp_timer_get_time();
    vm_state_set_wifi_setup(true, s_ap_ssid, s_ap_pass);
    vm_display_wake();      // show the instructions on the screen
    ESP_LOGW(TAG, "Modo configuración: conecta el móvil a '%s' (clave %s) y abre http://%s",
             s_ap_ssid, s_ap_pass, WIFI_PORTAL_IP_STR);
}

static void stop_portal(void)
{
    if (!s_portal_active) return;
    wifi_portal_stop();
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_ps(WIFI_PS_CONNECTED); // back to power save for the router connection
    s_portal_active = false;
    s_portal_clients = 0;
    vm_state_set_wifi_setup(false, NULL, NULL);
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
// TAREA GESTORA: all slow work (scans, mode changes, HTTP server) runs here,
// never in the event loop or the esp_timer task.
// ============================================================================
static void handle_retry(void)
{
    if (s_portal_active) return;

    if (s_num_networks == 0) {
        start_portal("El reloj no tiene ninguna red WiFi guardada.");
        return;
    }

    size_t tried, idx;
    portENTER_CRITICAL(&s_lock);
    tried = s_nets_tried;
    idx = s_current_net_idx;
    portEXIT_CRITICAL(&s_lock);

    // Credentials just entered on the phone failed: reopen setup at once with
    // the reason, instead of first cycling through the other networks
    if (s_just_saved && idx != 0) {
        char notice[96];
        snprintf(notice, sizeof(notice),
                 "No se pudo conectar a '%s'. Revisa la contraseña.", s_networks[0].ssid);
        s_just_saved = false;
        start_portal(notice);
        return;
    }

    if (tried >= s_num_networks) {
        start_portal("No se pudo conectar a ninguna red conocida.");
        return;
    }
    connect_current();
}

static void handle_apply(void)
{
    char ssid[33], pass[65];
    portENTER_CRITICAL(&s_lock);
    strlcpy(ssid, s_pending_ssid, sizeof(ssid));
    strlcpy(pass, s_pending_pass, sizeof(pass));
    portEXIT_CRITICAL(&s_lock);

    vTaskDelay(pdMS_TO_TICKS(APPLY_DELAY_MS));   // let the confirmation page arrive

    esp_err_t err = nvs_save_credentials(ssid, pass);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "No se pudieron guardar las credenciales (%s).", esp_err_to_name(err));
    }
    build_network_list();       // the saved network is now first
    stop_portal();
    s_just_saved = true;
    ESP_LOGI(TAG, "Probando la red guardada desde el móvil: '%s'.", ssid);
    start_cycle();
}

static void handle_portal_check(void)
{
    if (!s_portal_active || s_portal_clients > 0) return;
    int64_t idle_ms = (esp_timer_get_time() - s_portal_activity_us) / 1000;
    if (idle_ms >= WIFI_PORTAL_IDLE_TIMEOUT_MS) {
        ESP_LOGI(TAG, "Modo configuración sin uso; se vuelven a probar las redes conocidas.");
        stop_portal();
        start_cycle();
    }
}

static void wifi_mgr_task(void *arg)
{
    (void)arg;
    uint8_t cmd;
    while (1) {
        if (xQueueReceive(s_cmd_q, &cmd, portMAX_DELAY) != pdTRUE) continue;
        switch ((wifi_cmd_t)cmd) {
        case CMD_START:
            build_network_list();
            if (s_num_networks == 0) handle_retry();
            else start_cycle();
            break;
        case CMD_RETRY:         handle_retry();        break;
        case CMD_PORTAL_CHECK:  handle_portal_check(); break;
        case CMD_APPLY:         handle_apply();        break;
        case CMD_OPEN_PORTAL:
            start_portal("Configuración WiFi abierta desde el reloj.");
            break;
        case CMD_FORCE:
            stop_portal();
            start_cycle();
            break;
        }
    }
}

// ============================================================================
// TEMPORIZADORES Y MANEJADORES DE EVENTOS WIFI / IP (only bookkeeping here)
// ============================================================================
static void reconnect_timer_cb(void *arg) { (void)arg; post_cmd(CMD_RETRY); }
static void portal_timer_cb(void *arg)    { (void)arg; post_cmd(CMD_PORTAL_CHECK); }

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
{
    (void)arg;

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (!s_sta_started) {           // mode changes may raise it again
            s_sta_started = true;
            post_cmd(CMD_START);
        }

    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *disc = (wifi_event_sta_disconnected_t *)event_data;

        if (g_events) {
            xEventGroupClearBits(g_events, WIFI_CONNECTED_BIT);
        }
        vm_state_set_wifi(false, NULL, 0);
        if (s_portal_active) return;    // in setup mode: no automatic retries

        ESP_LOGW(TAG, "Desconectado de WiFi (motivo=%d).", disc ? (int)disc->reason : -1);

        // After WIFI_RETRIES_PER_NET failures, move to the next network
        portENTER_CRITICAL(&s_lock);
        s_retry_count++;
        if (s_retry_count >= WIFI_RETRIES_PER_NET) {
            s_retry_count = 0;
            s_nets_tried++;
            if (s_num_networks > 0) {
                s_current_net_idx = (s_current_net_idx + 1) % s_num_networks;
            }
        }
        portEXIT_CRITICAL(&s_lock);

        esp_timer_stop(s_reconnect_timer);
        esp_timer_start_once(s_reconnect_timer, RECONNECT_DELAY_US);

    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        s_portal_clients++;
        s_portal_activity_us = esp_timer_get_time();
        ESP_LOGI(TAG, "Móvil conectado al modo configuración.");

    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (s_portal_clients > 0) s_portal_clients--;
        s_portal_activity_us = esp_timer_get_time();

    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "IP obtenida: " IPSTR, IP2STR(&event->ip_info.ip));

        size_t idx;
        portENTER_CRITICAL(&s_lock);
        s_retry_count = 0;
        s_nets_tried = 0;
        idx = s_current_net_idx;
        portEXIT_CRITICAL(&s_lock);
        s_just_saved = false;

        wifi_ap_record_t ap_info = { 0 };
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            vm_state_set_wifi(true, (const char *)ap_info.ssid, ap_info.rssi);
            ESP_LOGI(TAG, "Conectado a '%s' (RSSI: %d dBm).", ap_info.ssid, ap_info.rssi);
        } else if (idx < s_num_networks) {
            vm_state_set_wifi(true, s_networks[idx].ssid, 0);
        }
        wifi_ps_type_t ps = WIFI_PS_NONE;
        esp_wifi_get_ps(&ps);
        if (ps == WIFI_PS_MAX_MODEM) {
            ESP_LOGI(TAG, "Ahorro WiFi máximo: escucha cada %d balizas.", WIFI_LISTEN_INTERVAL);
        } else {
            ESP_LOGI(TAG, "Ahorro WiFi %s.", ps == WIFI_PS_MIN_MODEM ? "mínimo (cada DTIM)" : "desactivado");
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

    s_cmd_q = xQueueCreate(8, sizeof(uint8_t));
    if (!s_cmd_q) return ESP_ERR_NO_MEM;
    if (xTaskCreate(wifi_mgr_task, "wifi_mgr", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    const esp_timer_create_args_t reconnect_args = {
        .callback = &reconnect_timer_cb,
        .name     = "wifi_reconn",
    };
    err = esp_timer_create(&reconnect_args, &s_reconnect_timer);
    if (err != ESP_OK) return err;

    const esp_timer_create_args_t portal_args = {
        .callback = &portal_timer_cb,
        .name     = "wifi_portal",
    };
    err = esp_timer_create(&portal_args, &s_portal_timer);
    if (err != ESP_OK) return err;
    esp_timer_start_periodic(s_portal_timer, PORTAL_CHECK_PERIOD_US);

    // Setup network name and password: fixed per boot, so a caregiver can read
    // them off the screen. Password = 8 random digits (WPA2 minimum length).
    uint8_t mac[6] = { 0 };
    esp_wifi_get_mac(WIFI_IF_AP, mac);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "VitaMove-%02X%02X", mac[4], mac[5]);
    snprintf(s_ap_pass, sizeof(s_ap_pass), "%08lu", (unsigned long)(esp_random() % 100000000UL));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_CONNECTED));    // see WIFI_POWER_SAVE_MAX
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
    post_cmd(CMD_FORCE);
}

void wifi_open_setup_portal(void)
{
    post_cmd(CMD_OPEN_PORTAL);
}

bool wifi_setup_active(void)
{
    return s_portal_active;
}
