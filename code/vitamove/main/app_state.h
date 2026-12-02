#pragma once

#include <stdint.h>
#include <stdbool.h>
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
extern EventGroupHandle_t g_events;

// Shared state among tasks (protected by mutex)
typedef struct {
    int16_t accel_x, accel_y, accel_z;  // Task 2
    uint8_t battery_pct;                // Task 8
    bool    charging;                   // Task 8
    double  lat, lon;                   // Task 7
    bool    gps_valid;                  // Task 7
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
