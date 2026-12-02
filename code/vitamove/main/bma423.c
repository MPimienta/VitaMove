#include "bma423.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "board_config.h"

static const char *TAG = "VitaMove_Accel";

// ============================================================================
// REGISTROS DEL BMA423
// ============================================================================
#define BMA423_REG_CHIP_ID      0x00
#define BMA423_REG_DATA_8       0x12    // ACC_X_LSB; 0x12..0x17 = X, Y, Z (LSB, MSB)
#define BMA423_REG_ACC_CONF     0x40
#define BMA423_REG_ACC_RANGE    0x41
#define BMA423_REG_PWR_CONF     0x7C
#define BMA423_REG_PWR_CTRL     0x7D

#define BMA423_CHIP_ID          0x13
#define BMA423_PWR_CTRL_ACC_EN  (1 << 2)

// ACC_CONF: bit 7 = performance mode, bits 6:4 = filter (0b010 = normal),
//           bits 3:0 = ODR (0x08 = 100 Hz)
#define BMA423_ACC_CONF_VALUE   ((1 << 7) | (0x02 << 4) | 0x08)
// ACC_RANGE: 0x00 = ±2g (1024 LSB/g)
#define BMA423_ACC_RANGE_VALUE  0x00

#define BMA423_I2C_TIMEOUT_MS   100

static i2c_master_dev_handle_t s_dev = NULL;

// ============================================================================
// I2C ACCESS
// ============================================================================
static esp_err_t bma423_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), BMA423_I2C_TIMEOUT_MS);
}

static esp_err_t bma423_read_regs(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, data, len, BMA423_I2C_TIMEOUT_MS);
}

// The data is 12 bits left-aligned in 16 bits (4 lower bits of LSB register are 0)
// Therefore divide by 16 returns the signed value
static int16_t bma423_raw_to_counts(uint8_t lsb, uint8_t msb)
{
    return ((int16_t)(((uint16_t)msb << 8) | lsb)) / 16;
}

// ============================================================================
// PUBLIC API
// ============================================================================
esp_err_t bma423_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) return ESP_ERR_INVALID_STATE;

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = ADDR_BMA423,
        .scl_speed_hz    = I2C_MASTER_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) return err;

    uint8_t chip_id = 0;
    err = bma423_read_regs(BMA423_REG_CHIP_ID, &chip_id, 1);
    if (err != ESP_OK) goto fail;
    if (chip_id != BMA423_CHIP_ID) {
        ESP_LOGE(TAG, "Chip ID inesperado: 0x%02X (esperado 0x%02X)", chip_id, BMA423_CHIP_ID);
        err = ESP_ERR_NOT_FOUND;
        goto fail;
    }

    // Without "advanced power save" to access the registers without waiting
    // TODO: Power saving politics shall be defined later
    err = bma423_write_reg(BMA423_REG_PWR_CONF, 0x00);
    if (err != ESP_OK) goto fail;
    vTaskDelay(pdMS_TO_TICKS(10));

    err = bma423_write_reg(BMA423_REG_ACC_CONF, BMA423_ACC_CONF_VALUE);
    if (err != ESP_OK) goto fail;

    err = bma423_write_reg(BMA423_REG_ACC_RANGE, BMA423_ACC_RANGE_VALUE);
    if (err != ESP_OK) goto fail;

    err = bma423_write_reg(BMA423_REG_PWR_CTRL, BMA423_PWR_CTRL_ACC_EN);
    if (err != ESP_OK) goto fail;

    // Margin for accelerometer start before first read
    vTaskDelay(pdMS_TO_TICKS(50));
    return ESP_OK;

fail:
    i2c_master_bus_rm_device(s_dev);
    s_dev = NULL;
    return err;
}

esp_err_t bma423_read_accel(int16_t *x, int16_t *y, int16_t *z)
{
    if (s_dev == NULL) return ESP_ERR_INVALID_STATE;

    uint8_t raw[6];
    esp_err_t err = bma423_read_regs(BMA423_REG_DATA_8, raw, sizeof(raw));
    if (err != ESP_OK) return err;

    *x = bma423_raw_to_counts(raw[0], raw[1]);
    *y = bma423_raw_to_counts(raw[2], raw[3]);
    *z = bma423_raw_to_counts(raw[4], raw[5]);
    return ESP_OK;
}
