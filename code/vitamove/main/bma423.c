#include "bma423.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "board_config.h"
#include "app_config.h"

static const char *TAG = "VitaMove_Accel";

// ============================================================================
// REGISTROS DEL BMA423
// ============================================================================
#define BMA423_REG_CHIP_ID      0x00
#define BMA423_REG_DATA_8       0x12    // ACC_X_LSB; 0x12..0x17 = X, Y, Z (LSB, MSB)
#define BMA423_REG_STEP_CNT_0   0x1E    // 0x1E..0x21: step counter, little endian
#define BMA423_REG_INTERNAL_ST  0x2A    // bits 4:0 = 0x01 when the feature engine runs
#define BMA423_REG_ACC_CONF     0x40
#define BMA423_REG_ACC_RANGE    0x41
#define BMA423_REG_INIT_CTRL    0x59
#define BMA423_REG_FEAT_ADDR_L  0x5B    // feature memory address, in 16-bit words: bits 3:0
#define BMA423_REG_FEAT_ADDR_H  0x5C    // ... bits 11:4
#define BMA423_REG_FEATURES_IN  0x5E    // data port for the feature memory
#define BMA423_REG_PWR_CONF     0x7C
#define BMA423_REG_PWR_CTRL     0x7D

#define BMA423_CHIP_ID          0x13
#define BMA423_PWR_CTRL_ACC_EN  (1 << 2)
#define BMA423_INTERNAL_ST_MSK  0x1F
#define BMA423_ASIC_INITIALIZED 0x01

// Feature area (Bosch Sensor API v2.14.13): 70 bytes
#define FEATURE_AREA_SIZE       70
#define FEAT_STEP_CNTR_BYTE     0x3B    // BMA423_STEP_CNTR_OFFSET + 1
#define FEAT_STEP_CNTR_EN       0x10

#define UPLOAD_CHUNK            64      // even; bytes per I2C write of the firmware
#define INIT_WAIT_MS            150     // datasheet: >= 140 ms after INIT_CTRL = 1
#define INIT_POLL_MS            50
#define INIT_POLL_MAX           10

// ACC_CONF: bit 7 = performance mode, bits 6:4 = filter (0b010 = normal),
//           bits 3:0 = ODR (0x08 = 100 Hz). The feature engine needs >= 25 Hz.
#define BMA423_ACC_CONF_VALUE   ((1 << 7) | (0x02 << 4) | 0x08)

// ACC_RANGE from ACCEL_RANGE_G (app_config.h): 0 = ±2 g, 1 = ±4 g, 2 = ±8 g, 3 = ±16 g.
// 12-bit data: 2048 / range counts per g (±8 g -> 256 LSB/g, 3.9 mg steps).
#if   ACCEL_RANGE_G == 2
#define BMA423_ACC_RANGE_VALUE  0x00
#elif ACCEL_RANGE_G == 4
#define BMA423_ACC_RANGE_VALUE  0x01
#elif ACCEL_RANGE_G == 8
#define BMA423_ACC_RANGE_VALUE  0x02
#elif ACCEL_RANGE_G == 16
#define BMA423_ACC_RANGE_VALUE  0x03
#else
#error "ACCEL_RANGE_G must be 2, 4, 8 or 16"
#endif

#define BMA423_I2C_TIMEOUT_MS   100

static i2c_master_dev_handle_t s_dev = NULL;
static bool    s_steps_ok;
static uint8_t s_feat_lsb, s_feat_msb;      // start of the feature area

// ============================================================================
// I2C ACCESS
// ============================================================================
static esp_err_t bma423_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), BMA423_I2C_TIMEOUT_MS);
}

static esp_err_t bma423_write_regs(uint8_t reg, const uint8_t *data, size_t len)
{
    uint8_t buf[1 + UPLOAD_CHUNK + 8];
    if (len > sizeof(buf) - 1) return ESP_ERR_INVALID_SIZE;
    buf[0] = reg;
    memcpy(buf + 1, data, len);
    return i2c_master_transmit(s_dev, buf, len + 1, BMA423_I2C_TIMEOUT_MS);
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
// FEATURE ENGINE (same sequence as Bosch's Sensor API: bma4_write_config_file)
// ============================================================================
static esp_err_t set_feature_addr(uint8_t lsb, uint8_t msb)
{
    esp_err_t err = bma423_write_reg(BMA423_REG_FEAT_ADDR_L, lsb & 0x0F);
    if (err == ESP_OK) err = bma423_write_reg(BMA423_REG_FEAT_ADDR_H, msb);
    return err;
}

static esp_err_t upload_feature_config(void)
{
    esp_err_t err = bma423_write_reg(BMA423_REG_INIT_CTRL, 0x00);
    if (err != ESP_OK) return err;

    uint8_t check[UPLOAD_CHUNK];
    for (size_t idx = 0; idx < BMA423_FEATURE_CONFIG_SIZE; idx += UPLOAD_CHUNK) {
        uint16_t word = (uint16_t)(idx / 2);
        uint8_t lsb = word & 0x0F, msb = (uint8_t)(word >> 4);

        err = set_feature_addr(lsb, msb);
        if (err == ESP_OK) err = bma423_write_regs(BMA423_REG_FEATURES_IN, bma423_feature_config + idx, UPLOAD_CHUNK);
        // Read back what was written (a corrupted load would give wrong steps)
        if (err == ESP_OK) err = set_feature_addr(lsb, msb);
        if (err == ESP_OK) err = bma423_read_regs(BMA423_REG_FEATURES_IN, check, UPLOAD_CHUNK);
        if (err != ESP_OK) return err;
        if (memcmp(check, bma423_feature_config + idx, UPLOAD_CHUNK) != 0) {
            ESP_LOGE(TAG, "Firmware de pasos: verificación fallida en el byte %u.", (unsigned)idx);
            return ESP_ERR_INVALID_CRC;
        }
    }

    err = bma423_write_reg(BMA423_REG_INIT_CTRL, 0x01);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(INIT_WAIT_MS));

    for (int i = 0; i < INIT_POLL_MAX; i++) {
        uint8_t st = 0;
        err = bma423_read_regs(BMA423_REG_INTERNAL_ST, &st, 1);
        if (err != ESP_OK) return err;
        if ((st & BMA423_INTERNAL_ST_MSK) == BMA423_ASIC_INITIALIZED) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(INIT_POLL_MS));
    }
    ESP_LOGE(TAG, "Firmware de pasos cargado pero el sensor no lo arrancó.");
    return ESP_ERR_TIMEOUT;
}

static esp_err_t read_feature_area(uint8_t *area)
{
    esp_err_t err = set_feature_addr(s_feat_lsb, s_feat_msb);
    if (err == ESP_OK) err = bma423_read_regs(BMA423_REG_FEATURES_IN, area, FEATURE_AREA_SIZE);
    return err;
}

static esp_err_t write_feature_area(const uint8_t *area)
{
    esp_err_t err = set_feature_addr(s_feat_lsb, s_feat_msb);
    if (err == ESP_OK) err = bma423_write_regs(BMA423_REG_FEATURES_IN, area, FEATURE_AREA_SIZE);
    return err;
}

// After a load the sensor itself points 0x5B/0x5C at the feature area
static esp_err_t remember_feature_addr(void)
{
    uint8_t lsb = 0, msb = 0;
    esp_err_t err = bma423_read_regs(BMA423_REG_FEAT_ADDR_L, &lsb, 1);
    if (err == ESP_OK) err = bma423_read_regs(BMA423_REG_FEAT_ADDR_H, &msb, 1);
    if (err == ESP_OK) { s_feat_lsb = lsb & 0x0F; s_feat_msb = msb; }
    return err;
}

// Is the engine already running with our step counter on (ESP32 restarted,
// sensor kept power)? Then keep it, and its count.
static bool features_already_running(void)
{
    uint8_t st = 0;
    if (bma423_read_regs(BMA423_REG_INTERNAL_ST, &st, 1) != ESP_OK) return false;
    if ((st & BMA423_INTERNAL_ST_MSK) != BMA423_ASIC_INITIALIZED) return false;
    if (remember_feature_addr() != ESP_OK) return false;
    uint8_t area[FEATURE_AREA_SIZE];
    if (read_feature_area(area) != ESP_OK) return false;
    return (area[FEAT_STEP_CNTR_BYTE] & FEAT_STEP_CNTR_EN) != 0;
}

static esp_err_t start_features(bool *reused)
{
    *reused = features_already_running();
    if (*reused) return ESP_OK;
    ESP_LOGI(TAG, "Cargando el firmware del contador de pasos (%d bytes)...",
             BMA423_FEATURE_CONFIG_SIZE);
    esp_err_t err = upload_feature_config();
    if (err == ESP_OK) err = remember_feature_addr();
    return err;
}

static esp_err_t enable_step_counter(void)
{
    uint8_t area[FEATURE_AREA_SIZE];
    esp_err_t err = read_feature_area(area);
    if (err != ESP_OK) return err;
    if (area[FEAT_STEP_CNTR_BYTE] & FEAT_STEP_CNTR_EN) return ESP_OK;
    area[FEAT_STEP_CNTR_BYTE] |= FEAT_STEP_CNTR_EN;
    err = write_feature_area(area);
    if (err != ESP_OK) return err;

    uint8_t check[FEATURE_AREA_SIZE];
    err = read_feature_area(check);
    if (err == ESP_OK && !(check[FEAT_STEP_CNTR_BYTE] & FEAT_STEP_CNTR_EN)) err = ESP_ERR_INVALID_RESPONSE;
    return err;
}

// ============================================================================
// PUBLIC API
// ============================================================================
esp_err_t bma423_init(i2c_master_bus_handle_t bus)
{
    if (bus == NULL) return ESP_ERR_INVALID_STATE;
    s_steps_ok = false;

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
    // (also needed to load the feature engine)
    // TODO: Power saving politics shall be defined later
    err = bma423_write_reg(BMA423_REG_PWR_CONF, 0x00);
    if (err != ESP_OK) goto fail;
    vTaskDelay(pdMS_TO_TICKS(10));

    // Feature engine first (Bosch's order). Not fatal: raw readings still work.
    bool feat_reused = false;
    esp_err_t feat = start_features(&feat_reused);
    bool feat_running = (feat == ESP_OK);
    if (!feat_running) {
        ESP_LOGE(TAG, "Contador de pasos no disponible (%s).", esp_err_to_name(feat));
    }

    err = bma423_write_reg(BMA423_REG_ACC_CONF, BMA423_ACC_CONF_VALUE);
    if (err != ESP_OK) goto fail;

    err = bma423_write_reg(BMA423_REG_ACC_RANGE, BMA423_ACC_RANGE_VALUE);
    if (err != ESP_OK) goto fail;

    // Read back: a wrong range scales every reading (and the fall thresholds)
    uint8_t range = 0xFF;
    err = bma423_read_regs(BMA423_REG_ACC_RANGE, &range, 1);
    if (err != ESP_OK) goto fail;
    if ((range & 0x03) != BMA423_ACC_RANGE_VALUE) {
        // Not fatal (activity still works), but the readings are not in the
        // expected scale: the task's scale check will keep warning.
        ESP_LOGE(TAG, "ACC_RANGE = 0x%02X tras escribir 0x%02X: el rango ±%d g no se aplicó.",
                 range, BMA423_ACC_RANGE_VALUE, ACCEL_RANGE_G);
    }

    err = bma423_write_reg(BMA423_REG_PWR_CTRL, BMA423_PWR_CTRL_ACC_EN);
    if (err != ESP_OK) goto fail;

    // Margin for accelerometer start before first read
    vTaskDelay(pdMS_TO_TICKS(50));

    if (feat_running) {
        esp_err_t se = enable_step_counter();
        s_steps_ok = (se == ESP_OK);
        if (s_steps_ok) {
            ESP_LOGI(TAG, "Contador de pasos activo (%s).",
                     feat_reused ? "ya estaba en marcha, se conserva la cuenta" : "firmware cargado");
        } else {
            ESP_LOGE(TAG, "No se pudo activar el contador de pasos (%s).", esp_err_to_name(se));
        }
    }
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

bool bma423_steps_available(void)
{
    return s_dev != NULL && s_steps_ok;
}

esp_err_t bma423_read_steps(uint32_t *steps)
{
    if (!bma423_steps_available()) return ESP_ERR_INVALID_STATE;
    uint8_t raw[4];
    esp_err_t err = bma423_read_regs(BMA423_REG_STEP_CNT_0, raw, sizeof(raw));
    if (err != ESP_OK) return err;
    *steps = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) | ((uint32_t)raw[2] << 16) | ((uint32_t)raw[3] << 24);
    return ESP_OK;
}
