#include "microphone.h"

#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/i2s_pdm.h"

#include "app_config.h"
#include "app_state.h"
#include "hw_init.h"
#include "voice_command.h"

static const char *TAG = "VitaMove_Mic";

#define MIC_MAX_SAMPLES         ((size_t)MIC_SAMPLE_RATE_HZ * MIC_MAX_RECORD_MS / 1000)
#define MIC_MIN_SAMPLES         ((size_t)MIC_SAMPLE_RATE_HZ * MIC_MIN_RECORD_MS / 1000)
#define MIC_BUF_BYTES           (MIC_MAX_SAMPLES * sizeof(int16_t))
#define MIC_CHUNK_SAMPLES       512
#define MIC_READ_TIMEOUT_MS     100
#define MIC_MAX_READ_TIMEOUTS   5

static TaskHandle_t s_mic_task = NULL;      // set by xTaskCreate() in mic_start()
static int16_t *s_psram_buf = NULL;         // permanent buffer when PSRAM exists
static volatile uint32_t s_dma_overflows = 0;
static int64_t s_last_tap_us = 0;
#include "driver/gpio.h"
#include "board_config.h"

// Test: while the PDM clock runs, the DATA pin should be about 50% high.
static void mic_probe_data_pin(void)
{
    const int N = 20000;
    int ones = 0;
    for (int i = 0; i < N; i++) ones += gpio_get_level(I2S_MIC_DATA);
    ESP_LOGI(TAG, "Pin DATA (GPIO%d): %d%% en alto", I2S_MIC_DATA, ones * 100 / N);
}
// ============================================================================
// PUBLIC API
// ============================================================================
esp_err_t mic_toggle_recording(void)
{
    if (s_mic_task == NULL) return ESP_ERR_INVALID_STATE;

    // One physical tap can produce several touch events: keep only the first
    int64_t now_us = esp_timer_get_time();
    if (now_us - s_last_tap_us < (int64_t)MIC_TAP_DEBOUNCE_MS * 1000) return ESP_OK;
    s_last_tap_us = now_us;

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

// Called by the I2S driver (ISR context) when the DMA queue was full and the
// oldest block of audio was dropped because the task did not read in time.
static bool IRAM_ATTR mic_on_recv_q_ovf(i2s_chan_handle_t handle, i2s_event_data_t *event,
                                        void *user_ctx)
{
    (void)handle; (void)event; (void)user_ctx;
    s_dma_overflows++;
    return false;   // no higher-priority task woken
}

// Throws away taps that arrived while not recording (during processing, or
// just after the max duration ended the recording). Without this, a late
// "stop" tap would start a new recording nobody asked for.
static void mic_discard_pending_taps(void)
{
    ulTaskNotifyTake(pdTRUE, 0);
}

// Records until another touch or the buffer is full.
// Returns the number of samples recorded.
static size_t mic_record(int16_t *buf, size_t max_samples)
{
    size_t got = 0;

    // Discards the PDM start (initial noise). The buffer is overwritten later.
    size_t settle_bytes = (size_t)MIC_SAMPLE_RATE_HZ * sizeof(int16_t) * MIC_SETTLE_MS / 1000;
    esp_err_t err = i2s_channel_read(rx_chan, buf, settle_bytes, &got, MIC_READ_TIMEOUT_MS);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "El micrófono no entregó datos al arrancar (%s).", esp_err_to_name(err));
    }

    size_t samples = 0;
    int timeouts = 0;

    while (samples < max_samples) {
        if (ulTaskNotifyTake(pdTRUE, 0) > 0) break;   // second touch, stop

        size_t want = MIC_CHUNK_SAMPLES;
        if (want > max_samples - samples) want = max_samples - samples;

        got = 0;
        err = i2s_channel_read(rx_chan, buf + samples, want * sizeof(int16_t),
                               &got, MIC_READ_TIMEOUT_MS);

        // A timeout can still return part of the chunk: keep it, so the audio
        // has no gap (the next read would otherwise overwrite it).
        samples += got / sizeof(int16_t);
        if (got > 0) timeouts = 0;

        if (err == ESP_ERR_TIMEOUT) {
            if (got == 0 && ++timeouts >= MIC_MAX_READ_TIMEOUTS) {
                ESP_LOGE(TAG, "El micrófono no entrega datos, se aborta la grabación.");
                break;
            }
            continue;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Error leyendo el micrófono (%s).", esp_err_to_name(err));
            break;
        }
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

    // double: a float sum of 48k squared values loses precision
    double acc = 0.0;
    int32_t peak = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t d = (int32_t)buf[i] - mean;
        acc += (double)d * (double)d;
        if (abs(d) > peak) peak = abs(d);
    }
    int32_t rms = (int32_t)sqrt(acc / (double)n);

    ESP_LOGI(TAG, "Grabadas %u muestras (%u ms), RMS=%d, pico=%d",
             (unsigned)n, (unsigned)(n * 1000 / MIC_SAMPLE_RATE_HZ), (int)rms, (int)peak);
}

// ============================================================================
// TASK
// ============================================================================
static void task_microphone(void *pvParameters)
{
    (void)pvParameters;
    ESP_LOGI(TAG, "Micrófono listo (push-to-talk, máximo %d ms).", MIC_MAX_RECORD_MS);

    while (1) {
        // Standby: I2S channel is disabled until the first touch
#if MIC_DEBUG_AUTORECORD_PERIOD_MS > 0
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(MIC_DEBUG_AUTORECORD_PERIOD_MS)) == 0) {
            ESP_LOGW(TAG, "PRUEBA: grabación automática (MIC_DEBUG_AUTORECORD_PERIOD_MS).");
        }
#else
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#endif

        // Buffer is ready before starting the microphone to avoid data loss.
        // With PSRAM it is reserved once; without it, it is borrowed from
        // internal RAM only while recording.
        int16_t *buf = s_psram_buf;
        if (buf == NULL) {
            buf = heap_caps_malloc(MIC_BUF_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        }
        if (buf == NULL) {
            ESP_LOGE(TAG, "Sin memoria para el buffer de audio (%u bytes, mayor bloque libre %u).",
                     (unsigned)MIC_BUF_BYTES,
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            mic_discard_pending_taps();
            continue;
        }

        esp_err_t err = i2s_channel_enable(rx_chan);
        mic_probe_data_pin();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "No se pudo habilitar el canal I2S (%s).", esp_err_to_name(err));
            if (buf != s_psram_buf) heap_caps_free(buf);
            mic_discard_pending_taps();
            continue;
        }
        s_dma_overflows = 0;
        xEventGroupSetBits(g_events, MIC_RECORDING_BIT);
        ESP_LOGI(TAG, "Grabando...");

        size_t n = mic_record(buf, MIC_MAX_SAMPLES);

        i2s_channel_disable(rx_chan);
        xEventGroupClearBits(g_events, MIC_RECORDING_BIT);
        ESP_LOGI(TAG, "Grabación terminada.");

        if (s_dma_overflows > 0) {
            ESP_LOGW(TAG, "Se perdieron %u bloques de audio (la tarea no leyó a tiempo).",
                     (unsigned)s_dma_overflows);
        }

        mic_log_stats(buf, n);
        if (n >= MIC_MIN_SAMPLES) {
            voice_cmd_t cmd = voice_recognize(buf, n);
            voice_dispatch(cmd);
        } else {
            ESP_LOGI(TAG, "Grabación demasiado corta (< %d ms), se ignora.", MIC_MIN_RECORD_MS);
        }

        if (buf != s_psram_buf) heap_caps_free(buf);

        // Taps made while recognising (or a late "stop" after the max time)
        // must not start a new recording.
        mic_discard_pending_taps();
    }
}

esp_err_t mic_start(void)
{
    if (s_mic_task != NULL) return ESP_OK;
    if (rx_chan == NULL) {
        ESP_LOGE(TAG, "Canal I2S no inicializado; micrófono desactivado.");
        return ESP_ERR_INVALID_STATE;
    }

    s_psram_buf = heap_caps_malloc(MIC_BUF_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_psram_buf == NULL) {
        ESP_LOGW(TAG, "Sin PSRAM: el buffer de audio (%u bytes) se pedirá a la RAM interna en "
                      "cada grabación y puede fallar con WiFi activo. Activa CONFIG_SPIRAM.",
                 (unsigned)MIC_BUF_BYTES);
    }

    // Must be registered while the channel is disabled (it is, until a tap)
    i2s_event_callbacks_t cbs = { .on_recv_q_ovf = mic_on_recv_q_ovf };
    esp_err_t err = i2s_channel_register_event_callback(rx_chan, &cbs, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "No se pudo registrar el aviso de desbordamiento I2S (%s).",
                 esp_err_to_name(err));
    }

    // The handle is written before the task can run, so mic_toggle_recording()
    // never sees a half-started task.
    if (xTaskCreate(task_microphone, "Mic_Task", MIC_TASK_STACK, NULL, 5, &s_mic_task) != pdPASS) {
        s_mic_task = NULL;
        heap_caps_free(s_psram_buf);
        s_psram_buf = NULL;
        ESP_LOGE(TAG, "No se pudo crear la tarea del micrófono.");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
