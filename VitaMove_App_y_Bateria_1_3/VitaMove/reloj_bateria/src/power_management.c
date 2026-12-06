#include "power_management.h"
#include "battery_model.h"
#include "app_state.h"
#include "pmu.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* AXP202 register layout checked against lewisxhe/AXP202X_Library.
   Read-only: no charger voltage/current, rails or IRQ changes. */
static esp_err_t read_reg(uint8_t reg, uint8_t *value)
{
    if (!pmu_dev_handle) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(pmu_dev_handle, &reg, 1, value, 1, 100);
}

void task_power_management(void *pvParameters)
{
    (void)pvParameters;
    vm_battery_model_t model = {0};
    while (1) {
        uint8_t status = 0, charge = 0, pct = 0;
        bool ok = read_reg(0x00, &status) == ESP_OK &&
                  read_reg(0x01, &charge) == ESP_OK &&
                  read_reg(0xB9, &pct) == ESP_OK;
        /* bit7 in percentage register means gauge disabled, not valid data. */
        bool valid = ok && (charge & (1u << 5)) && !(pct & 0x80) && pct <= 100;
        bool usb = ok && (status & (1u << 5));
        bool charging = valid && (charge & (1u << 6));
        const char *state = !valid ? "unknown" : charging ? "charging" :
                            usb ? (pct == 100 ? "full" : "external_power") :
                            "discharging";
        int64_t now = esp_timer_get_time() / 1000;
        int remaining = vm_battery_estimate(&model, valid ? pct : -1,
                                            valid && !usb && !charging, now);
        vm_state_set_energy(valid, pct, charging, usb, state, remaining, now);
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
