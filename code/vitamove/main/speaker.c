#include "speaker.h"

#include <math.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "driver/i2s_std.h"

#include "app_config.h"
#include "board_config.h"
#include "pmu.h"

static const char *TAG = "VitaMove_Speaker";

#define SPK_CHUNK_SAMPLES   256
#define SPK_FADE_MS         5       // fade in/out: avoids clicks
#define SPK_AMP_WAKE_MS     20      // MAX98357 start-up after power on
#define SPK_TAIL_MS         30      // silence at the end before cutting power

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static i2s_chan_handle_t s_tx = NULL;
static SemaphoreHandle_t s_lock = NULL;

esp_err_t speaker_init(void)
{
    if (s_tx) return ESP_OK;

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;

    // I2S1: I2S0 is reserved for the PDM microphone (ESP32: PDM only on I2S0)
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(SPK_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;     // send zeros when there is no data: silence, not a buzz
    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx, NULL);
    if (err != ESP_OK) {
        s_tx = NULL;
        return err;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(SPK_SAMPLE_RATE_HZ),
        // Stereo with the same sample on both slots: the MAX98357A plays the
        // left, the right or (L+R)/2 depending on how SD_MODE is wired, so
        // this works whatever the board does.
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = SPK_I2S_BCK,
            .ws   = SPK_I2S_WS,
            .dout = SPK_I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    err = i2s_channel_init_std_mode(s_tx, &std_cfg);
    if (err != ESP_OK) {
        i2s_del_channel(s_tx);
        s_tx = NULL;
        return err;
    }
    ESP_LOGI(TAG, "Altavoz listo (I2S%d, %d Hz).", SPK_I2S_PORT, SPK_SAMPLE_RATE_HZ);
    return ESP_OK;
}

// Writes silence-free tone samples; phase is kept between chunks so the
// sine is continuous.
static esp_err_t play_tone(uint32_t freq_hz, uint32_t duration_ms, uint8_t volume_pct)
{
    int16_t buf[SPK_CHUNK_SAMPLES * 2];     // L, R interleaved
    const uint32_t total = (uint32_t)SPK_SAMPLE_RATE_HZ * duration_ms / 1000;
    uint32_t fade = (uint32_t)SPK_SAMPLE_RATE_HZ * SPK_FADE_MS / 1000;
    if (fade * 2 > total) fade = total / 2;

    const float amp = 32767.0f * (float)volume_pct / 100.0f;
    const float step = 2.0f * (float)M_PI * (float)freq_hz / (float)SPK_SAMPLE_RATE_HZ;
    float phase = 0.0f;

    for (uint32_t done = 0; done < total; ) {
        uint32_t n = total - done;
        if (n > SPK_CHUNK_SAMPLES) n = SPK_CHUNK_SAMPLES;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t k = done + i;
            float env = 1.0f;
            if (fade > 0 && k < fade)              env = (float)k / (float)fade;
            else if (fade > 0 && k >= total - fade) env = (float)(total - k) / (float)fade;
            int16_t s = (int16_t)(amp * env * sinf(phase));
            buf[2 * i]     = s;     // left
            buf[2 * i + 1] = s;     // right
            phase += step;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
        }
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_tx, buf, n * 2 * sizeof(int16_t), &written,
                                          pdMS_TO_TICKS(1000));
        if (err != ESP_OK) return err;
        done += n;
    }
    return ESP_OK;
}

esp_err_t speaker_beep(uint32_t freq_hz, uint32_t duration_ms, uint8_t volume_pct)
{
    if (!s_tx) return ESP_ERR_INVALID_STATE;
    if (freq_hz == 0 || freq_hz >= SPK_SAMPLE_RATE_HZ / 2 || duration_ms == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (volume_pct > 100) volume_pct = 100;

    xSemaphoreTake(s_lock, portMAX_DELAY);

    esp_err_t err = pmu_set_audio_power(true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo encender LDO4 (amplificador): %s", esp_err_to_name(err));
        xSemaphoreGive(s_lock);
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(SPK_AMP_WAKE_MS));

#if SPEAKER_DEBUG_TEST_PERIOD_MS > 0
    // Test: confirm the amp rails are on at 3.3 V
    // LDO4 (V3): 0x12 bit 3, 0x28 low nibble = F. LDO3 (V1): 0x12 bit 6, 0x29 = 0x68.
    uint8_t r12 = 0, r28 = 0, r29 = 0;
    if (pmu_read(0x12, &r12) == ESP_OK && pmu_read(0x28, &r28) == ESP_OK &&
        pmu_read(0x29, &r29) == ESP_OK) {
        ESP_LOGI(TAG, "AXP202 0x12=%02X | LDO4 %s %s | LDO3 %s %s",
                 r12,
                 (r12 & 0x08) ? "ON" : "OFF", ((r28 & 0x0F) == 0x0F) ? "3.3 V" : "otro voltaje",
                 (r12 & 0x40) ? "ON" : "OFF", (r29 == 0x68) ? "3.3 V" : "otro voltaje");
    }
#endif

    err = i2s_channel_enable(s_tx);
    if (err == ESP_OK) {
        err = play_tone(freq_hz, duration_ms, volume_pct);
        // Let the DMA play out the last samples (auto_clear then sends zeros)
        vTaskDelay(pdMS_TO_TICKS(SPK_TAIL_MS));
        i2s_channel_disable(s_tx);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error reproduciendo el tono: %s", esp_err_to_name(err));
    }

    pmu_set_audio_power(false);
    xSemaphoreGive(s_lock);
    return err;
}

// ============================================================================
// TEST
// ============================================================================
#if SPEAKER_DEBUG_TEST_PERIOD_MS > 0
static void speaker_test_task(void *pv)
{
    (void)pv;
    static const uint32_t freqs[] = { 440, 880, 1760 };
    while (1) {
        for (size_t i = 0; i < sizeof(freqs) / sizeof(freqs[0]); i++) {
            ESP_LOGW(TAG, "PRUEBA: tono %u Hz, volumen %d%%.", (unsigned)freqs[i], SPEAKER_DEBUG_VOLUME_PCT);
            speaker_beep(freqs[i], 300, SPEAKER_DEBUG_VOLUME_PCT);
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        vTaskDelay(pdMS_TO_TICKS(SPEAKER_DEBUG_TEST_PERIOD_MS));
    }
}
#endif

void speaker_start_test_task(void)
{
#if SPEAKER_DEBUG_TEST_PERIOD_MS > 0
    if (!s_tx) return;
    xTaskCreate(speaker_test_task, "Spk_Test", 3072, NULL, 3, NULL);
#endif
}
