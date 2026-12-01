#include "wifi_manager.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"

#include "app_config.h"
#include "app_state.h"

static const char *TAG = "VitaMove_Main";

// ============================================================================
// WIFI with priorities (home = 1, hotspot = 2)
// ============================================================================
typedef struct { const char *ssid; const char *pass; } wifi_net_t;

static const wifi_net_t WIFI_NETS[] = {
    { WIFI_SSID_HOME,    WIFI_PASS_HOME    },
    { WIFI_SSID_HOTSPOT, WIFI_PASS_HOTSPOT },
};
#define WIFI_NET_COUNT (sizeof(WIFI_NETS) / sizeof(WIFI_NETS[0]))

static int s_wifi_net_idx = 0;
static int s_wifi_retries = 0;
static esp_timer_handle_t s_wifi_retry_timer;

static void wifi_apply_network(int idx)
{
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid,     WIFI_NETS[idx].ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, WIFI_NETS[idx].pass, sizeof(cfg.sta.password));
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    ESP_LOGI(TAG, "WiFi: red objetivo = '%s' (prioridad %d)", WIFI_NETS[idx].ssid, idx + 1);
}

static void wifi_retry_timer_cb(void *arg)
{
    esp_wifi_connect();
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(g_events, WIFI_CONNECTED_BIT);

        uint64_t delay_us = 2ULL * 1000000ULL;
        if (++s_wifi_retries >= WIFI_RETRIES_PER_NET) {
            s_wifi_retries = 0;
            s_wifi_net_idx = (s_wifi_net_idx + 1) % WIFI_NET_COUNT;
            wifi_apply_network(s_wifi_net_idx);
            // If all networks have been tried, wait longer
            if (s_wifi_net_idx == 0) delay_us = 30ULL * 1000000ULL;
        }
        esp_timer_stop(s_wifi_retry_timer);
        esp_timer_start_once(s_wifi_retry_timer, delay_us);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "WiFi conectado, IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        s_wifi_retries = 0;
        xEventGroupSetBits(g_events, WIFI_CONNECTED_BIT);
    }
}

esp_err_t wifi_init(void)
{
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) return err;

    const esp_timer_create_args_t timer_args = {
        .callback = wifi_retry_timer_cb,
        .name = "wifi_retry",
    };
    err = esp_timer_create(&timer_args, &s_wifi_retry_timer);
    if (err != ESP_OK) return err;

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL);

    esp_wifi_set_mode(WIFI_MODE_STA);
    wifi_apply_network(0);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);   // Modem power saving
    return esp_wifi_start();
}
