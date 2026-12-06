#include "app_state.h"
#include <string.h>
#include "esp_timer.h"

EventGroupHandle_t g_events;

static vm_state_t        g_state;
SemaphoreHandle_t g_state_mutex;

QueueHandle_t g_cmd_queue;

// Returns a consistent snapshot of the shared state.
// Energy fields are sanitised here so every reader (display, telemetry, ...)
// gets the same view: a reading older than VM_BATTERY_STALE_MS (or none yet)
// is reported as unknown, and battery_pct is 0 whenever battery_valid is false.
vm_state_t vm_state_get(void)
{
    vm_state_t copy;
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    copy = g_state;
    xSemaphoreGive(g_state_mutex);

    int64_t now_ms = esp_timer_get_time() / 1000;
    bool stale = copy.battery_sample_ms == 0 ||
                 now_ms - copy.battery_sample_ms > VM_BATTERY_STALE_MS;
    if (stale) {
        copy.battery_valid = false;
        copy.charging = false;
        copy.usb_connected = false;
        strlcpy(copy.battery_state, "unknown", sizeof(copy.battery_state));
    }
    if (!copy.battery_valid) {
        copy.battery_pct = 0;
        copy.battery_remaining_min = -1;
        copy.battery_from_voltage = false;
    }
    return copy;
}

void vm_state_set_accel(int16_t x, int16_t y, int16_t z)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.accel_x = x; g_state.accel_y = y; g_state.accel_z = z;
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_location(double lat, double lon)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.lat = lat; g_state.lon = lon; g_state.gps_valid = true;
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_wifi(bool connected, const char *ssid, int8_t rssi)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.wifi_connected = connected;
    g_state.wifi_rssi = rssi;
    if (connected && ssid) {
        strlcpy(g_state.wifi_ssid, ssid, sizeof(g_state.wifi_ssid));
    } else {
        g_state.wifi_ssid[0] = '\0';
    }
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_wifi_setup(bool active, const char *ap_ssid, const char *ap_pass)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.wifi_setup_active = active;
    strlcpy(g_state.wifi_setup_ssid, (active && ap_ssid) ? ap_ssid : "", sizeof(g_state.wifi_setup_ssid));
    strlcpy(g_state.wifi_setup_pass, (active && ap_pass) ? ap_pass : "", sizeof(g_state.wifi_setup_pass));
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_time(const struct tm *t)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.rtc_time = *t;
    g_state.time_valid = true;
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_alarm(uint8_t hour, uint8_t min, const char *label)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.alarm_enabled = true;
    g_state.alarm_triggered = false;
    g_state.alarm_hour = hour;
    g_state.alarm_min = min;
    strlcpy(g_state.alarm_label, (label && label[0]) ? label : "Ejercicio / Medicacion",
            sizeof(g_state.alarm_label));
    xSemaphoreGive(g_state_mutex);
}

void vm_state_clear_alarm(void)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.alarm_triggered = false;
    xSemaphoreGive(g_state_mutex);
}

bool vm_state_evaluate_alarm(const struct tm *now, bool hw_af, int *last_triggered_min)
{
    bool fire_now = false;
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    if (g_state.alarm_enabled &&
        (hw_af || (now->tm_hour == g_state.alarm_hour && now->tm_min == g_state.alarm_min))) {
        if (*last_triggered_min != now->tm_min) {
            *last_triggered_min = now->tm_min;
            g_state.alarm_triggered = true;
            fire_now = true;
        }
    } else if (now->tm_min != g_state.alarm_min) {
        *last_triggered_min = -1;
    }
    xSemaphoreGive(g_state_mutex);
    return fire_now;
}

void vm_display_wake(void)
{
    if (g_events) {
        xEventGroupSetBits(g_events, DISPLAY_WAKE_BIT);
    }
}

void vm_state_set_energy(bool valid, uint8_t pct, bool charging, bool usb,
                         const char *state, int remaining_min, int64_t sample_ms,
                         bool from_voltage)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.battery_valid = valid;
    g_state.battery_from_voltage = valid && from_voltage;
    g_state.battery_pct = valid ? pct : 0;
    g_state.charging = charging;          // valid even if the gauge is not
    g_state.usb_connected = usb;
    g_state.battery_remaining_min = valid ? remaining_min : -1;
    g_state.battery_sample_ms = sample_ms;
    strlcpy(g_state.battery_state, state ? state : "unknown", sizeof(g_state.battery_state));
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_power_debug(const char *txt)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    strlcpy(g_state.power_debug, txt ? txt : "", sizeof(g_state.power_debug));
    xSemaphoreGive(g_state_mutex);
}
