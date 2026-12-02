#include "microphone.h"

#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "driver/i2s_pdm.h"

#include "app_config.h"
#include "app_state.h"
#include "hw_init.h"
#include "voice_command.h"

static const char *TAG = "VitaMove_Mic";

#define MIC_MAX_SAMPLES         ((size_t)MIC_SAMPLE_RATE_HZ * MIC_MAX_RECORD_MS / 1000)
#define MIC_CHUNK_SAMPLES       512
#define MIC_READ_TIMEOUT_MS     100
#define MIC_MAX_READ_TIMEOUTS   5

static TaskHandle_t s_mic_task = NULL;

// ============================================================================
// PUBLIC API
// ============================================================================
esp_err_t mic_toggle_recording(void)
{
    if (s_mic_task == NULL) return ESP_ERR_INVALID_STATE;
    xTaskNotifyGive(s_mic_task);
    return ESP_OK;
}

bool mic_is_recording(void)
{
    return (xEventGroupGetBits(g_events) & MIC_RECORDING_BIT) != 0;
}

// ============================================================================
// RECORDING
// ============================================================================

// Tries to use PSRAM before internal RAM
static int16_t *mic_alloc_buffer(size_t samples)
{
    size_t bytes = samples * sizeof(int16_t);
    int16_t *buf = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        buf = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    return buf;
}

// Records until another touch or the buffer is full
// Returns the number of samples recorded
static size_t mic_record(int16_t *buf, size_t max_samples)
{
    size_t got = 0;

    // Discards the PDM start (initial noise)
    size_t settle_bytes = (size_t)MIC_SAMPLE_RATE_HZ * sizeof(int16_t) * MIC_SETTLE_MS / 1000;
    i2s_channel_read(rx_chan, buf, settle_bytes, &got, MIC_READ_TIMEOUT_MS);

    size_t samples = 0;
    int timeouts = 0;

    while (samples < max_samples) {
        if (ulTaskNotifyTake(pdTRUE, 0) > 0) break;   // second touch, stop

        size_t want = MIC_CHUNK_SAMPLES;
        if (want > max_samples - samples) want = max_samples - samples;

        got = 0;
        esp_err_t err = i2s_channel_read(rx_chan, buf + samples, want * sizeof(int16_t),
                                         &got, MIC_READ_TIMEOUT_MS);
        if (err == ESP_ERR_TIMEOUT) {
            if (++timeouts >= MIC_MAX_READ_TIMEOUTS) {
                ESP_LOGE(TAG, "El micrófono no entrega datos, se aborta la grabación.");
                break;
            }
            continue;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Error leyendo el micrófono (%s).", esp_err_to_name(err));
            break;
        }
        timeouts = 0;
        samples += got / sizeof(int16_t);
    }

    if (samples >= max_samples) {
        ESP_LOGI(TAG, "Se alcanzó el tiempo máximo de grabación.");
    }
    return samples;
}

// Basic stats to verify that the microphone works
static void mic_log_stats(const int16_t *buf, size_t n)
{
    if (n == 0) {
        ESP_LOGW(TAG, "Grabación vacía.");
        return;
    }

    int64_t sum = 0;
    for (size_t i = 0; i < n; i++) sum += buf[i];
    int32_t mean = (int32_t)(sum / (int64_t)n);

    float acc = 0.0f;
    int32_t peak = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t d = (int32_t)buf[i] - mean;
        acc += (float)d * (float)d;
        if (abs(d) > peak) peak = abs(d);
    }
    int32_t rms = (int32_t)sqrtf(acc / (float)n);

    ESP_LOGI(TAG, "Grabadas %u muestras (%u ms), RMS=%d, pico=%d",
             (unsigned)n, (unsigned)(n * 1000 / MIC_SAMPLE_RATE_HZ), (int)rms, (int)peak);
}

// ============================================================================
// TASK
// ============================================================================
void task_microphone(void *pvParameters)
{
    s_mic_task = xTaskGetCurrentTaskHandle();
    ESP_LOGI(TAG, "Micrófono listo (push-to-talk, máximo %d ms).", MIC_MAX_RECORD_MS);

    while (1) {
        // Standby: Channel I2S is disabled until first touch
#if MIC_DEBUG_AUTORECORD_PERIOD_MS > 0
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(MIC_DEBUG_AUTORECORD_PERIOD_MS)) == 0) {
            ESP_LOGW(TAG, "PRUEBA: grabación automática (MIC_DEBUG_AUTORECORD_PERIOD_MS).");
        }
#else
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#endif

        // Buffer is reserved before starting the microphone to avoid data loss
        int16_t *buf = mic_alloc_buffer(MIC_MAX_SAMPLES);
        if (buf == NULL) {
            ESP_LOGE(TAG, "Sin memoria para el buffer de audio (%u bytes).",
                     (unsigned)(MIC_MAX_SAMPLES * sizeof(int16_t)));
            continue;
        }

        esp_err_t err = i2s_channel_enable(rx_chan);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "No se pudo habilitar el canal I2S (%s).", esp_err_to_name(err));
            heap_caps_free(buf);
            continue;
        }
        xEventGroupSetBits(g_events, MIC_RECORDING_BIT);
        ESP_LOGI(TAG, "Grabando...");

        size_t n = mic_record(buf, MIC_MAX_SAMPLES);

        i2s_channel_disable(rx_chan);
        xEventGroupClearBits(g_events, MIC_RECORDING_BIT);
        ESP_LOGI(TAG, "Grabación terminada.");

        mic_log_stats(buf, n);
        voice_cmd_t cmd = voice_recognize(buf, n);
        voice_dispatch(cmd);

        heap_caps_free(buf);
    }
}
