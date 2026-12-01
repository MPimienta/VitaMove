#include "pmu.h"

#include "driver/i2c_master.h"

#include "board_config.h"
#include "hw_init.h"

i2c_master_dev_handle_t pmu_dev_handle;     // AXP202 (used by Task 8)

// Turn on minimum rails of AXP202 for display. 
// Complete power management is done in Task 8.
esp_err_t pmu_init(void)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = ADDR_AXP202,
        .scl_speed_hz    = I2C_MASTER_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(i2c_bus_0_handle, &dev_cfg, &pmu_dev_handle);
    if (err != ESP_OK) return err;

    uint8_t reg = AXP202_REG_POWER_OUT_CTRL;
    uint8_t val = 0;
    err = i2c_master_transmit_receive(pmu_dev_handle, &reg, 1, &val, 1, 100);
    if (err != ESP_OK) return err;

    val |= AXP202_LDO2_BIT;
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(pmu_dev_handle, buf, sizeof(buf), 100);
}
