#pragma once

// ============================================================================
// PIN DEFINITION (LILYGO T-Watch 2020 V3)
// ============================================================================

//Backlight pin TFT_BL and SPI buffer
#define TFT_BL              15
#define TFT_MAX_TRANSFER_SZ (240 * 40 * sizeof(uint16_t))

// I2C 0 (PMU AXP202, Acel. BMA423, RTC PCF8563)
#define I2C_MASTER_SCL_IO           22
#define I2C_MASTER_SDA_IO           21
#define I2C_MASTER_NUM              I2C_NUM_0
#define I2C_MASTER_FREQ_HZ          400000

// I2C 1 (Touch FT6336U exclusive)
#define I2C_TOUCH_SCL_IO            32
#define I2C_TOUCH_SDA_IO            23
#define I2C_TOUCH_NUM               I2C_NUM_1
#define I2C_TOUCH_FREQ_HZ           400000

// I2C Addresses
#define ADDR_AXP202                 0x35
#define ADDR_BMA423                 0x19
#define ADDR_PCF8563                0x51
#define ADDR_FT6336                 0x38
#define ADDR_DRV2605                0x5A    // haptic driver: only on T-Watch 2020 V2

// AXP202: control register over power output
#define AXP202_REG_POWER_OUT_CTRL   0x12
#define AXP202_LDO2_BIT             (1 << 2)   // LDO2: display/backlight
#define AXP202_LDO4_BIT             (1 << 3)   // LDO4: audio amplifier on 2020 V3
#define AXP202_LDO3_BIT             (1 << 6)   // LDO3: audio amplifier on 2020 V1 (unused on V3)

// I2S (Mic PDM SPM1423HM4H-B)
#define I2S_MIC_PORT                I2S_NUM_0
#define I2S_MIC_CLK                 0
#define I2S_MIC_DATA                2

// I2S (Speaker amplifier MAX98357A). I2S1: PDM RX only works on I2S0.
#define SPK_I2S_PORT                I2S_NUM_1
#define SPK_I2S_BCK                 26
#define SPK_I2S_WS                  25
#define SPK_I2S_DOUT                33

// SPI (Display ST7789V)
#define TFT_SPI_HOST                SPI3_HOST
#define TFT_MISO                    -1 // Unused
#define TFT_MOSI                    19
#define TFT_SCLK                    18
#define TFT_CS                      5
#define TFT_DC                      27

// GPIOs (Motor and Interrupts)
#define MOTOR_PIN                   4
#define PMU_IRQ_PIN                 35
#define RTC_IRQ_PIN                 37
#define TOUCH_IRQ_PIN               38
#define BMA_IRQ_PIN                 39
