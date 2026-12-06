#include "power_management.h"
#include "battery_model.h"
#include "app_state.h"
#include "pmu.h"
#include <stdio.h>
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "VitaMove_Power";

/* AXP202 register layout checked against lewisxhe/AXP202X_Library.
   Read-only: no charger voltage/current, rails or IRQ changes.
   (The fuel gauge's coulomb counter is switched on once in pmu_init.) */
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

// Battery voltage ADC, used to confirm that a reported battery is real
#define AXP202_REG_ADC_EN1          0x82    // bit7 = battery voltage ADC enabled
#define AXP202_ADC_BATT_V_EN        (1u << 7)
#define AXP202_REG_BATT_V_H         0x78    // battery voltage [11:4]
#define AXP202_REG_BATT_V_L         0x79    // battery voltage [3:0], 1.1 mV/LSB

// Right after power-up the AXP202 can report "battery present, 0 %" for a few
// seconds before its detection settles. A battery is only accepted when its
// voltage is plausible and it has been detected on consecutive reads.
#define VM_BATT_MIN_PLAUSIBLE_MV    2500    // below this no usable Li-ion cell
#define VM_BATT_CONFIRM_READS       2       // consecutive detections required

// Diagnostics only
#define AXP202_REG_COULOMB_CTRL     0xB8    // bit7 = coulomb counter enabled
#define AXP202_REG_IC_TYPE          0x03    // chip ID: 0x41 = AXP202
#define AXP202_REG_APS_V_H          0x7E    // system (APS) voltage [11:4]
#define AXP202_REG_APS_V_L          0x7F    // APS voltage [3:0], 1.4 mV/LSB
#define POWER_LOG_EVERY_N           12      // also log every 60 s without changes

// Fallback when the gauge has no data (0xB9 = 127) on battery: approximate %
// from the battery voltage. Typical Li-ion curve with a light load, 4.2 V = full
// (AXP202 default charge voltage). Only used without USB, since the charger
// raises the voltage. The voltage is averaged to smooth WiFi current bursts.
static const struct { int mv; int pct; } k_vbat_curve[] = {
    { 4200, 100 }, { 4100, 90 }, { 4000, 80 }, { 3920, 70 }, { 3870, 60 },
    { 3820,  50 }, { 3790, 40 }, { 3770, 30 }, { 3740, 20 }, { 3680, 10 },
    { 3450,   5 }, { 3000,  0 },
};
#define VBAT_CURVE_LEN  (sizeof(k_vbat_curve) / sizeof(k_vbat_curve[0]))

static int pct_from_voltage(int mv)
{
    if (mv >= k_vbat_curve[0].mv) return 100;
    for (size_t i = 0; i + 1 < VBAT_CURVE_LEN; i++) {
        int hi_mv = k_vbat_curve[i].mv,     hi_p = k_vbat_curve[i].pct;
        int lo_mv = k_vbat_curve[i + 1].mv, lo_p = k_vbat_curve[i + 1].pct;
        if (mv >= lo_mv) {
            return lo_p + (mv - lo_mv) * (hi_p - lo_p) / (hi_mv - lo_mv);
        }
    }
    return 0;
}

// Smoothing of Vbat for the voltage estimate: exponential average over about
// VBAT_SMOOTH_N samples (12 x 5 s = ~1 min), kept x16 for integer precision.
#define VBAT_SMOOTH_N           12

// While on battery the shown % only goes down (no up/down jitter). A drop is
// accepted after DROP_CONFIRM_READS consecutive lower readings (10 s), so one
// momentary dip (WiFi burst, screen on) cannot pull it down.
#define DROP_CONFIRM_READS      2

typedef struct {
    int  shown;         // -1 = not started (resets on USB/charging/source change)
    int  lower_streak;  // consecutive readings below 'shown'
    int  lower_max;     // highest of those lower readings (least pessimistic)
    bool from_voltage;  // source the ratchet started with
} pct_ratchet_t;

static int ratchet_apply(pct_ratchet_t *r, int pct, bool discharging, bool from_voltage)
{
    if (!discharging || r->shown < 0 || r->from_voltage != from_voltage) {
        r->shown = discharging ? pct : -1;
        r->lower_streak = 0;
        r->from_voltage = from_voltage;
        return pct;
    }
    if (pct < r->shown) {
        r->lower_max = (r->lower_streak == 0 || pct > r->lower_max) ? pct : r->lower_max;
        if (++r->lower_streak >= DROP_CONFIRM_READS) {
            r->shown = r->lower_max;
            r->lower_streak = 0;
        }
    } else {
        r->lower_streak = 0;   // equal or higher: hold the current value
    }
    return r->shown;
}

// Model is ~1.6 KB: keep it out of the task stack
static vm_battery_model_t s_model;

static esp_err_t read_reg(uint8_t reg, uint8_t *value)
{
    if (!pmu_dev_handle) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(pmu_dev_handle, &reg, 1, value, 1, 100);
}

static esp_err_t read_vbat_mv(int *mv)
{
    uint8_t vh = 0, vl = 0;
    esp_err_t err = read_reg(AXP202_REG_BATT_V_H, &vh);
    if (err == ESP_OK) err = read_reg(AXP202_REG_BATT_V_L, &vl);
    if (err == ESP_OK) *mv = (int)((((uint32_t)vh << 4) | (vl & 0x0F)) * 11u / 10u);
    return err;
}

// Logs raw PMU registers so a "--%" on screen can be traced to its cause
static void log_diagnostics(esp_err_t err, uint8_t status, uint8_t charge,
                            uint8_t raw_pct, uint8_t adc_en, int vbat_mv,
                            bool batt_confirmed, const char *state)
{
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Lectura AXP202 fallida (%s) -> %s", esp_err_to_name(err), state);
        return;
    }
    uint8_t coulomb = 0, ic_type = 0, ah = 0, al = 0;
    read_reg(AXP202_REG_COULOMB_CTRL, &coulomb);
    read_reg(AXP202_REG_IC_TYPE, &ic_type);
    // APS = system supply measured by the same ADC as Vbat (enabled by default).
    // ~4.5-5 V on USB proves the voltage readings work, so Vbat=0 is real.
    int aps_mv = -1;
    if (read_reg(AXP202_REG_APS_V_H, &ah) == ESP_OK && read_reg(AXP202_REG_APS_V_L, &al) == ESP_OK) {
        aps_mv = (int)((((uint32_t)ah << 4) | (al & 0x0F)) * 14u / 10u);
    }
    ESP_LOGI(TAG, "AXP202 ID=%02X%s APS=%d mV", ic_type,
             ic_type == 0x41 ? " (AXP202 ok)" : " (ID inesperado)", aps_mv);

    ESP_LOGI(TAG, "AXP202 0x00=%02X 0x01=%02X 0xB9=%02X 0x82=%02X 0xB8=%02X | "
                  "VBUS=%d bateria=%d(confirmada=%d) cargando=%d gauge=%s%u%% Vbat=%d mV -> %s",
             status, charge, raw_pct, adc_en, coulomb,
             (status & AXP202_VBUS_PRESENT) != 0, (charge & AXP202_BATT_PRESENT) != 0,
             batt_confirmed, (charge & AXP202_CHARGING) != 0,
             (raw_pct & AXP202_PERCENT_INVALID) ? "INVALIDO " : "",
             (unsigned)(raw_pct & 0x7F), vbat_mv, state);
}

void task_power_management(void *pvParameters)
{
    (void)pvParameters;
    vm_battery_model_reset(&s_model);

    uint32_t cycles = 0;
    uint8_t prev_status = 0xFF, prev_charge = 0xFF, prev_pct = 0xFF;
    bool prev_confirmed = false;
    esp_err_t prev_err = ESP_OK;
    int detect_count = 0;
    int vbat_avg_x16 = -1;  // averaged Vbat x16 for the voltage fallback (-1 = reset)
    pct_ratchet_t ratchet = { .shown = -1 };

    while (1) {
        uint8_t status = 0, charge = 0, raw_pct = 0, adc_en = 0;
        int vbat_mv = 0;
        esp_err_t err = read_reg(AXP202_REG_POWER_STATUS, &status);
        if (err == ESP_OK) err = read_reg(AXP202_REG_CHARGE_STATUS, &charge);
        if (err == ESP_OK) err = read_reg(AXP202_REG_BATT_PERCENT, &raw_pct);
        if (err == ESP_OK) err = read_reg(AXP202_REG_ADC_EN1, &adc_en);
        if (err == ESP_OK) err = read_vbat_mv(&vbat_mv);
        bool ok = (err == ESP_OK);

        // Battery flag alone is not trusted: voltage must be plausible (when the
        // voltage ADC is enabled) and the detection must repeat on consecutive reads
        bool vbat_ok = !(adc_en & AXP202_ADC_BATT_V_EN) || vbat_mv >= VM_BATT_MIN_PLAUSIBLE_MV;
        bool detected = ok && (charge & AXP202_BATT_PRESENT) && vbat_ok;
        detect_count = detected ? (detect_count < VM_BATT_CONFIRM_READS ? detect_count + 1
                                                                        : detect_count)
                                : 0;
        bool batt_present = detect_count >= VM_BATT_CONFIRM_READS;

        // Power source facts do not depend on the fuel gauge being valid
        bool usb          = ok && (status & AXP202_VBUS_PRESENT);
        bool charging     = batt_present && (charge & AXP202_CHARGING);

        // Percentage: fuel gauge first; voltage estimate only if the gauge has no
        // data, the battery runs the watch (no USB) and the voltage is measured
        bool gauge_ok = batt_present && !(raw_pct & AXP202_PERCENT_INVALID) && raw_pct <= 100;

        bool use_voltage = batt_present && !usb && (adc_en & AXP202_ADC_BATT_V_EN);
        if (use_voltage) {
            vbat_avg_x16 = (vbat_avg_x16 < 0)
                         ? vbat_mv * 16
                         : vbat_avg_x16 + (vbat_mv * 16 - vbat_avg_x16) / VBAT_SMOOTH_N;
        } else {
            vbat_avg_x16 = -1;
        }
        bool from_voltage = !gauge_ok && use_voltage;

        bool valid = gauge_ok || from_voltage;
        int raw = gauge_ok     ? raw_pct
                : from_voltage ? pct_from_voltage(vbat_avg_x16 / 16)
                : 0;

        // On battery: only downward steps; anything else passes straight through
        bool discharging_now = valid && !usb && !charging;
        uint8_t pct = valid ? (uint8_t)ratchet_apply(&ratchet, raw, discharging_now, from_voltage)
                            : 0;
        if (!valid) ratchet.shown = -1;

        const char *state;
        if (!ok)            state = "unknown";
        else if (charging)  state = "charging";
        else if (usb)       state = (valid && pct >= VM_BATT_FULL_MIN_PCT) ? "full"
                                                                           : "external_power";
        else if (valid)     state = "discharging";
        else                state = "unknown";

        int64_t now = esp_timer_get_time() / 1000;
        int remaining = vm_battery_estimate(&s_model, valid ? pct : -1,
                                            discharging_now, now);
        vm_state_set_energy(valid, pct, charging, usb, state, remaining, now, from_voltage);

#if VM_POWER_DEBUG_SCREEN
        // #n = loop counter (proves the task is alive), b = battery flag (0x01 bit5),
        // c = confirmed, v = Vbat mV, g = raw gauge 0xB9 in decimal (0..100 ok,
        // 127 = no data, >=128 = invalid bit set), u = USB, e = I2C error
        {
            char dbg[40];
            if (ok) {
                // s = source of the %: g = gauge, v = voltage estimate, - = none
                // r = raw % before the down-only filter
                snprintf(dbg, sizeof(dbg), "#%lu b%d c%d v%d g%u u%d s%c r%d",
                         (unsigned long)(cycles % 10), (charge & AXP202_BATT_PRESENT) != 0,
                         batt_present, vbat_mv, raw_pct, usb,
                         gauge_ok ? 'g' : from_voltage ? 'v' : '-', raw);
            } else {
                snprintf(dbg, sizeof(dbg), "#%lu I2C err 0x%X",
                         (unsigned long)(cycles % 10), (unsigned)err);
            }
            vm_state_set_power_debug(dbg);
        }
#endif

        bool changed = err != prev_err || status != prev_status ||
                       charge != prev_charge || raw_pct != prev_pct ||
                       batt_present != prev_confirmed;
        if (changed || cycles % POWER_LOG_EVERY_N == 0) {
            log_diagnostics(err, status, charge, raw_pct, adc_en, vbat_mv, batt_present, state);
        }
        prev_err = err; prev_status = status; prev_charge = charge; prev_pct = raw_pct;
        prev_confirmed = batt_present;
        cycles++;

        vTaskDelay(pdMS_TO_TICKS(POWER_TASK_PERIOD_MS));
    }
}
