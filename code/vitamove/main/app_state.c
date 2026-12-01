#include "app_state.h"

EventGroupHandle_t g_events;

static vm_state_t        g_state;
SemaphoreHandle_t g_state_mutex;

QueueHandle_t g_cmd_queue;

vm_state_t vm_state_get(void)
{
    vm_state_t copy;
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    copy = g_state;
    xSemaphoreGive(g_state_mutex);
    return copy;
}

void vm_state_set_accel(int16_t x, int16_t y, int16_t z)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.accel_x = x; g_state.accel_y = y; g_state.accel_z = z;
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_battery(uint8_t pct, bool charging)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.battery_pct = pct; g_state.charging = charging;
    xSemaphoreGive(g_state_mutex);
}

void vm_state_set_location(double lat, double lon)
{
    xSemaphoreTake(g_state_mutex, portMAX_DELAY);
    g_state.lat = lat; g_state.lon = lon; g_state.gps_valid = true;
    xSemaphoreGive(g_state_mutex);
}
