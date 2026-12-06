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

i2c_master_dev_handle_t pmu_dev_handle;     // AXP202 (used by Task 8)

// Read-modify-write: sets bits in a register, leaving the others unchanged
static esp_err_t pmu_set_bits(uint8_t reg, uint8_t bits)
{
    uint8_t val = 0;
    esp_err_t err = i2c_master_transmit_receive(pmu_dev_handle, &reg, 1, &val, 1, 100);
    if (err != ESP_OK) return err;
    if ((val & bits) == bits) return ESP_OK;     // already set

    uint8_t buf[2] = { reg, (uint8_t)(val | bits) };
    return i2c_master_transmit(pmu_dev_handle, buf, sizeof(buf), 100);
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

    // Not critical for boot: without it the battery % falls back to voltage
    esp_err_t cc = pmu_set_bits(AXP202_REG_COULOMB_CTRL, AXP202_COULOMB_EN);
    if (cc == ESP_OK) {
        ESP_LOGI(TAG, "Contador coulomb del AXP202 activado (medidor de batería).");
    } else {
        ESP_LOGW(TAG, "No se pudo activar el contador coulomb (%s).", esp_err_to_name(cc));
    }
    return ESP_OK;
}
