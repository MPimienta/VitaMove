#include "power_management.h"
#include "battery_model.h"
#include "app_state.h"
#include "pmu.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "VitaMove_Power";

/* AXP202 register layout checked against lewisxhe/AXP202X_Library.
   Read-only: no charger voltage/current, rails or IRQ changes. */
#define AXP202_REG_POWER_STATUS     0x00
#define AXP202_REG_CHARGE_STATUS    0x01
#define AXP202_REG_BATT_PERCENT     0xB9

#define AXP202_VBUS_PRESENT         (1u << 5)   // reg 0x00
#define AXP202_BATT_PRESENT         (1u << 5)   // reg 0x01
#define AXP202_CHARGING             (1u << 6)   // reg 0x01
#define AXP202_PERCENT_INVALID      (1u << 7)   // reg 0xB9: gauge not valid

// The charger stops (charging bit = 0) before the gauge always reaches 100 %.
// With USB and a battery present, no charging and gauge >= this -> "full".
#define VM_BATT_FULL_MIN_PCT        95

#define POWER_TASK_PERIOD_MS        5000

// Diagnostics only (read-only): ADC enables, coulomb counter, battery voltage
#define AXP202_REG_ADC_EN1          0x82    // bit7 = battery voltage ADC
#define AXP202_REG_COULOMB_CTRL     0xB8    // bit7 = coulomb counter enabled
#define AXP202_REG_BATT_V_H         0x78    // battery voltage [11:4]
#define AXP202_REG_BATT_V_L         0x79    // battery voltage [3:0], 1.1 mV/LSB
#define POWER_LOG_EVERY_N           12      // also log every 60 s without changes

// Model is ~1.6 KB: keep it out of the task stack
static vm_battery_model_t s_model;

static esp_err_t read_reg(uint8_t reg, uint8_t *value)
{
    if (!pmu_dev_handle) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(pmu_dev_handle, &reg, 1, value, 1, 100);
}

// Logs raw PMU registers so a "--%" on screen can be traced to its cause
static void log_diagnostics(esp_err_t err, uint8_t status, uint8_t charge,
                            uint8_t raw_pct, const char *state)
{
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Lectura AXP202 fallida (%s) -> %s", esp_err_to_name(err), state);
        return;
    }
    uint8_t adc_en = 0, coulomb = 0, vh = 0, vl = 0;
    int vbat_mv = -1;
    if (read_reg(AXP202_REG_BATT_V_H, &vh) == ESP_OK &&
        read_reg(AXP202_REG_BATT_V_L, &vl) == ESP_OK) {
        vbat_mv = (int)((((uint32_t)vh << 4) | (vl & 0x0F)) * 11u / 10u);
    }
    read_reg(AXP202_REG_ADC_EN1, &adc_en);
    read_reg(AXP202_REG_COULOMB_CTRL, &coulomb);

    ESP_LOGI(TAG, "AXP202 0x00=%02X 0x01=%02X 0xB9=%02X 0x82=%02X 0xB8=%02X | "
                  "VBUS=%d bateria=%d cargando=%d gauge=%s%u%% Vbat=%d mV -> %s",
             status, charge, raw_pct, adc_en, coulomb,
             (status & AXP202_VBUS_PRESENT) != 0, (charge & AXP202_BATT_PRESENT) != 0,
             (charge & AXP202_CHARGING) != 0,
             (raw_pct & AXP202_PERCENT_INVALID) ? "INVALIDO " : "",
             (unsigned)(raw_pct & 0x7F), vbat_mv, state);
}

void task_power_management(void *pvParameters)
{
    (void)pvParameters;
    vm_battery_model_reset(&s_model);

    uint32_t cycles = 0;
    uint8_t prev_status = 0xFF, prev_charge = 0xFF, prev_pct = 0xFF;
    esp_err_t prev_err = ESP_OK;

    while (1) {
        uint8_t status = 0, charge = 0, raw_pct = 0;
        esp_err_t err = read_reg(AXP202_REG_POWER_STATUS, &status);
        if (err == ESP_OK) err = read_reg(AXP202_REG_CHARGE_STATUS, &charge);
        if (err == ESP_OK) err = read_reg(AXP202_REG_BATT_PERCENT, &raw_pct);
        bool ok = (err == ESP_OK);

        // Power source facts do not depend on the fuel gauge being valid
        bool usb          = ok && (status & AXP202_VBUS_PRESENT);
        bool batt_present = ok && (charge & AXP202_BATT_PRESENT);
        bool charging     = batt_present && (charge & AXP202_CHARGING);

        // Percentage only when a battery is present and the gauge reports valid data
        bool valid  = batt_present && !(raw_pct & AXP202_PERCENT_INVALID) && raw_pct <= 100;
        uint8_t pct = valid ? raw_pct : 0;

        const char *state;
        if (!ok)            state = "unknown";
        else if (charging)  state = "charging";
        else if (usb)       state = (valid && pct >= VM_BATT_FULL_MIN_PCT) ? "full"
                                                                           : "external_power";
        else if (valid)     state = "discharging";
        else                state = "unknown";

        int64_t now = esp_timer_get_time() / 1000;
        int remaining = vm_battery_estimate(&s_model, valid ? pct : -1,
                                            valid && !usb && !charging, now);
        vm_state_set_energy(valid, pct, charging, usb, state, remaining, now);

        bool changed = err != prev_err || status != prev_status ||
                       charge != prev_charge || raw_pct != prev_pct;
        if (changed || cycles % POWER_LOG_EVERY_N == 0) {
            log_diagnostics(err, status, charge, raw_pct, state);
        }
        prev_err = err; prev_status = status; prev_charge = charge; prev_pct = raw_pct;
        cycles++;

        vTaskDelay(pdMS_TO_TICKS(POWER_TASK_PERIOD_MS));
    }
}
