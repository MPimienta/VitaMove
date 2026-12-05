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
#define DISPLAY_WAKE_BIT    BIT2
extern EventGroupHandle_t g_events;

// Shared state among tasks (protected by mutex)
typedef struct {
    int16_t accel_x, accel_y, accel_z;  // Task 2
    uint8_t battery_pct;                // Task 8
    bool    charging;                   // Task 8
    bool battery_valid, usb_connected;
    int battery_remaining_min;
    int64_t battery_sample_ms;
    char battery_state[20];
    double  lat, lon;                   // Task 7
    bool    gps_valid;

    //Estado wifi
    bool wifi_connected;
    int8_t wifi_rssi;
    char wifi_ssid[33];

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

// Voice command queue (Task 3 -> Task 4)
typedef struct {
    char cmd[32];
} vm_command_t;
extern QueueHandle_t g_cmd_queue;

vm_state_t vm_state_get(void);
void vm_state_set_accel(int16_t x, int16_t y, int16_t z);
void vm_state_set_battery(uint8_t pct, bool charging);
void vm_state_set_location(double lat, double lon);

void vm_state_set_wifi(bool connected, const char *ssid, int8_t rssi);
void vm_state_set_time(const struct tm *t);
void vm_state_set_alarm(uint8_t hour, uint8_t min, const char *label);
void vm_state_clear_alarm(void);
bool vm_state_evaluate_alarm(const struct tm *now, bool hw_af, int *last_triggered_min);
void vm_display_wake(void);

void vm_state_set_energy(bool valid, uint8_t pct, bool charging, bool usb,
                         const char *state, int remaining_min, int64_t sample_ms);
