#include "pmu.h"

#include "driver/i2c_master.h"
#include "esp_log.h"

#include "board_config.h"
#include "hw_init.h"

static const char *TAG = "VitaMove_PMU";

// Coulomb counter control. Needed by the AXP202 fuel gauge: with the counter
// off (0xB8 = 0x00, the default) register 0xB9 reads 127 ("no data") while the
// watch runs on battery (observed on hardware 2026-12-06).
#define AXP202_REG_COULOMB_CTRL     0xB8
#define AXP202_COULOMB_EN           (1 << 7)

// LDO2/LDO4 voltage: bits 7..4 = LDO2, bits 3..0 = LDO4 (table, 0xF = 3.3 V)
#define AXP202_REG_LDO24_VOLT       0x28
#define AXP202_LDO4_VOLT_MASK       0x0F
#define AXP202_LDO4_3300MV          0x0F

// LDO3 voltage: bit 7 = mode (0 = normal LDO), bits 6..0 = (mV - 700) / 25
#define AXP202_REG_LDO3_VOLT        0x29
#define AXP202_LDO3_3300MV          ((3300 - 700) / 25)     // 0x68

// The amp is on LDO4 in the 2020 V3 and on LDO3 in the 2020 V1 (same pins).
// Both are switched together so the code works on either model.
#define AXP202_AUDIO_RAILS          (AXP202_LDO3_BIT | AXP202_LDO4_BIT)

i2c_master_dev_handle_t pmu_dev_handle;     // AXP202 (used by Task 8)

esp_err_t pmu_read(uint8_t reg, uint8_t *val)
{
    if (!pmu_dev_handle) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(pmu_dev_handle, &reg, 1, val, 1, 100);
}

static esp_err_t pmu_write(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(pmu_dev_handle, buf, sizeof(buf), 100);
}

// Read-modify-write: changes only the bits in mask, leaving the others unchanged
static esp_err_t pmu_update_bits(uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t val = 0;
    esp_err_t err = pmu_read(reg, &val);
    if (err != ESP_OK) return err;
    uint8_t new_val = (uint8_t)((val & ~mask) | (value & mask));
    if (new_val == val) return ESP_OK;           // already as wanted
    return pmu_write(reg, new_val);
}

static esp_err_t pmu_set_bits(uint8_t reg, uint8_t bits)
{
    return pmu_update_bits(reg, bits, bits);
}

// Turns on the display rail and the fuel gauge's coulomb counter.
// Complete power management (sleep, rails off) is done in Task 8.
esp_err_t pmu_init(void)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = ADDR_AXP202,
        .scl_speed_hz    = I2C_MASTER_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(i2c_bus_0_handle, &dev_cfg, &pmu_dev_handle);
    if (err != ESP_OK) return err;

    err = pmu_set_bits(AXP202_REG_POWER_OUT_CTRL, AXP202_LDO2_BIT);   // LDO2: display
    if (err != ESP_OK) return err;

    // Audio rails: voltage set once (3.3 V), the rails stay off until a
    // sound plays (pmu_set_audio_power)
    esp_err_t av = pmu_update_bits(AXP202_REG_LDO24_VOLT, AXP202_LDO4_VOLT_MASK, AXP202_LDO4_3300MV);
    if (av == ESP_OK) av = pmu_write(AXP202_REG_LDO3_VOLT, AXP202_LDO3_3300MV);
    if (av == ESP_OK) av = pmu_update_bits(AXP202_REG_POWER_OUT_CTRL, AXP202_AUDIO_RAILS, 0);
    if (av != ESP_OK) {
        ESP_LOGW(TAG, "No se pudo configurar LDO3/LDO4 (audio): %s", esp_err_to_name(av));
    }

    // Not critical for boot: without it the battery % falls back to voltage
    esp_err_t cc = pmu_set_bits(AXP202_REG_COULOMB_CTRL, AXP202_COULOMB_EN);
    if (cc == ESP_OK) {
        ESP_LOGI(TAG, "Contador coulomb del AXP202 activado (medidor de batería).");
    } else {
        ESP_LOGW(TAG, "No se pudo activar el contador coulomb (%s).", esp_err_to_name(cc));
    }
    return ESP_OK;
}

esp_err_t pmu_set_audio_power(bool on)
{
    if (!pmu_dev_handle) return ESP_ERR_INVALID_STATE;
    return pmu_update_bits(AXP202_REG_POWER_OUT_CTRL, AXP202_AUDIO_RAILS, on ? AXP202_AUDIO_RAILS : 0);
}
