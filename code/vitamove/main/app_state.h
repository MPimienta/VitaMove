#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_bit_defs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"

// ============================================================================
// SHARED GLOBAL STATE AMONG TASKS
// ============================================================================

// Network event group
#define WIFI_CONNECTED_BIT  BIT0
#define MQTT_CONNECTED_BIT  BIT1
#define MIC_RECORDING_BIT   BIT2
#define DISPLAY_WAKE_BIT    BIT3
#define CMD_PENDING_BIT     BIT4    // voice command queued: wakes the telemetry task
extern EventGroupHandle_t g_events;

// Shared state among tasks (protected by mutex)
typedef struct {
    int16_t accel_x, accel_y, accel_z;  // Task 2
    uint8_t battery_pct;                // Task 8: 0..100, only meaningful if battery_valid
    bool    charging;                   // Task 8: charger active (independent of gauge)
    bool    battery_valid;              // Task 8: percentage valid and fresh
    bool    battery_from_voltage;       // Task 8: % estimated from voltage (gauge had no data)
    bool    usb_connected;              // Task 8: VBUS present (not the same as charging)
    int     battery_remaining_min;      // Task 8: estimate, -1 = not available
    int64_t battery_sample_ms;          // Task 8: esp_timer ms of last PMU read
    char    battery_state[20];          // unknown/charging/discharging/external_power/full
    char    power_debug[40];            // raw PMU values for the screen (VM_POWER_DEBUG_SCREEN)
    double  lat, lon;                   // Task 7
    bool    gps_valid;

    //Estado wifi
    bool wifi_connected;
    int8_t wifi_rssi;
    char wifi_ssid[33];
    bool wifi_setup_active;             // setup mode: watch's own network + web page
    char wifi_setup_ssid[33];           // network the phone must join
    char wifi_setup_pass[16];           // its password (shown on screen)

    //Reloj RTC y recordatorios
    struct tm rtc_time;
    bool time_valid;
    bool alarm_enabled;
    bool alarm_triggered;
    uint8_t alarm_hour;
    uint8_t alarm_min;
    char alarm_label[32];
} vm_state_t;

extern SemaphoreHandle_t g_state_mutex;

// Voice command queue (mic task -> telemetry task)
typedef struct {
    char    cmd[32];
    int64_t uptime_ms;      // esp_timer ms when it was said (timestamp if sent later)
    bool    urgent;         // SOS: sent first, never dropped for a normal command
} vm_command_t;
extern QueueHandle_t g_cmd_queue;

// Energy readings older than this are reported as unknown by vm_state_get()
#define VM_BATTERY_STALE_MS 15000

// Debug aid: 1 = show raw PMU values on screen instead of the energy line, to
// debug battery readings without USB (no serial log). Normally 0.
#define VM_POWER_DEBUG_SCREEN 0

vm_state_t vm_state_get(void);
void vm_state_set_accel(int16_t x, int16_t y, int16_t z);
void vm_state_set_location(double lat, double lon);

void vm_state_set_wifi(bool connected, const char *ssid, int8_t rssi);
void vm_state_set_wifi_setup(bool active, const char *ap_ssid, const char *ap_pass);
void vm_state_set_time(const struct tm *t);
void vm_state_set_alarm(uint8_t hour, uint8_t min, const char *label);
void vm_state_clear_alarm(void);
bool vm_state_evaluate_alarm(const struct tm *now, bool hw_af, int *last_triggered_min);
void vm_display_wake(void);

void vm_state_set_energy(bool valid, uint8_t pct, bool charging, bool usb,
                         const char *state, int remaining_min, int64_t sample_ms,
                         bool from_voltage);
void vm_state_set_power_debug(const char *txt);
