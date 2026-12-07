#include "hw_init.h"

#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/i2s_pdm.h"

#include "app_config.h"
#include "board_config.h"

static const char *TAG = "VitaMove_HW";

// ============================================================================
// HANDLES
// ============================================================================
i2c_master_bus_handle_t i2c_bus_0_handle;
i2c_master_bus_handle_t i2c_touch_bus_handle;
i2s_chan_handle_t rx_chan;                  // PDM mic handle (NULL if init failed)

// ============================================================================
// HW INIT FUNCTIONS
// ============================================================================

esp_err_t init_i2c_bus(void) {
    i2c_master_bus_config_t i2c_mst_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_MASTER_NUM,
        .scl_io_num = I2C_MASTER_SCL_IO,
        .sda_io_num = I2C_MASTER_SDA_IO,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&i2c_mst_config, &i2c_bus_0_handle);
}

esp_err_t init_i2c_touch_bus(void) {
    i2c_master_bus_config_t i2c_mst_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_TOUCH_NUM,
        .scl_io_num = I2C_TOUCH_SCL_IO,
        .sda_io_num = I2C_TOUCH_SDA_IO,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&i2c_mst_config, &i2c_touch_bus_handle);
}

esp_err_t init_spi_bus(void) {
    spi_bus_config_t buscfg = {
        .miso_io_num = TFT_MISO,
        .mosi_io_num = TFT_MOSI,
        .sclk_io_num = TFT_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = TFT_MAX_TRANSFER_SZ,
    };
    return spi_bus_initialize(TFT_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
}

esp_err_t init_i2s_mic(void) {
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_MIC_PORT, I2S_ROLE_MASTER);
    // Bigger DMA buffer than the default (~90 ms): the mic task shares the CPU
    // with higher/equal priority tasks and must not drop audio if it is late.
    chan_cfg.dma_desc_num  = MIC_DMA_DESC_NUM;
    chan_cfg.dma_frame_num = MIC_DMA_FRAME_NUM;
    esp_err_t err = i2s_new_channel(&chan_cfg, NULL, &rx_chan);
    if (err != ESP_OK) {
        rx_chan = NULL;
        return err;
    }

    i2s_pdm_rx_config_t pdm_rx_cfg = {
        .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(MIC_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .clk = I2S_MIC_CLK,
            .din = I2S_MIC_DATA,
            .invert_flags = {
                .clk_inv = false,
            },
        },
    };
    // If recordings come out silent (RMS ~0), the mic may be on the other slot:
    // pdm_rx_cfg.slot_cfg.slot_mask = I2S_PDM_SLOT_RIGHT;

    // Channel remains initialized but DISABLED (push-to-talk, Task 3):
    // Mic task does i2s_channel_enable() when starting to record
    // and i2s_channel_disable when ending to save battery
    err = i2s_channel_init_pdm_rx_mode(rx_chan, &pdm_rx_cfg);
    if (err != ESP_OK) {
        // Leave rx_chan NULL so mic_start() knows the mic is unusable
        i2s_del_channel(rx_chan);
        rx_chan = NULL;
    }
    return err;
}

void init_gpios(void) {
    uint64_t irq_pin_sel = (1ULL<<PMU_IRQ_PIN) | (1ULL<<RTC_IRQ_PIN) | (1ULL<<TOUCH_IRQ_PIN) | (1ULL<<BMA_IRQ_PIN);
    gpio_config_t io_conf_irq = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = irq_pin_sel,
        .pull_up_en = 0,
        .pull_down_en = 0
    };
    gpio_config(&io_conf_irq);

    uint64_t output_pin_sel = (1ULL<<MOTOR_PIN) | (1ULL<<TFT_DC) | (1ULL<<TFT_BL);
    gpio_config_t io_conf_out = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = output_pin_sel,
        .pull_down_en = 0,
        .pull_up_en = 0
    };
    gpio_config(&io_conf_out);

    gpio_set_level(MOTOR_PIN, 0); // Turn off motor
    gpio_set_level(TFT_BL, 0);
}

// Check what I2C devices answer (initial_diagnosis)
void scan_i2c_devices(void)
{
    struct { i2c_master_bus_handle_t bus; uint8_t addr; const char *name; } devs[] = {
        { i2c_bus_0_handle,     ADDR_AXP202,  "AXP202 (PMU)"   },
        { i2c_bus_0_handle,     ADDR_BMA423,  "BMA423 (acel.)" },
        { i2c_bus_0_handle,     ADDR_PCF8563, "PCF8563 (RTC)"  },
        { i2c_touch_bus_handle, ADDR_FT6336,  "FT6336 (touch)" },
    };
    for (size_t i = 0; i < sizeof(devs) / sizeof(devs[0]); i++) {
        if (devs[i].bus == NULL) continue;
        esp_err_t err = i2c_master_probe(devs[i].bus, devs[i].addr, 100);
        if (err == ESP_OK) ESP_LOGI(TAG, "  [OK]  %s en 0x%02X", devs[i].name, devs[i].addr);
        else               ESP_LOGW(TAG, "  [--]  %s en 0x%02X no responde", devs[i].name, devs[i].addr);
    }

    // Model check: V1, V2 and V3 have the same chips above. Only the V2 has a
    // DRV2605L, and the V2 has no speaker and no microphone (GPS instead).
    if (i2c_bus_0_handle &&
        i2c_master_probe(i2c_bus_0_handle, ADDR_DRV2605, 100) == ESP_OK) {
        ESP_LOGW(TAG, "  DRV2605L en 0x%02X: esto es un T-Watch 2020 V2 "
                      "(sin altavoz ni micrófono).", ADDR_DRV2605);
    } else {
        ESP_LOGI(TAG, "  Sin DRV2605L: T-Watch 2020 V1 o V3 (con altavoz; micrófono solo en V3).");
    }
}
