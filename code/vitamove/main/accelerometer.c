#include "accelerometer.h"

#include <stdbool.h>
#include <math.h>
#include <stdint.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"

#include "app_config.h"
#include "app_state.h"
#include "hw_init.h"
#include "bma423.h"
#include "activity.h"
#include "fall_detect.h"
#include "fall_alert.h"
#include "steps.h"

static const char *TAG = "VitaMove_Accel";

// The shared state (shown in telemetry) does not need every reading
#define STATE_EVERY_N_SAMPLES   (100 / ACCEL_READ_PERIOD_MS)    // ~10 Hz

// Steps: the sensor counter is read once per second
#define STEPS_EVERY_N_SAMPLES   (1000 / ACCEL_READ_PERIOD_MS)
#define MIN_VALID_EPOCH_S       1704067200      // 2024-01-01: older = clock not set

static void steps_poll(int64_t now_ms)
{
    uint32_t count = 0;
    bool ok = bma423_steps_available() && bma423_read_steps(&count) == ESP_OK;
    struct tm local;
    time_t t = time(NULL);
    bool dated = t >= MIN_VALID_EPOCH_S && localtime_r(&t, &local) != NULL;
    steps_update(ok, count, dated ? &local : NULL, now_ms);
}

// Scale check: at rest the magnitude must be ~1 g. A wrong range setting
// (e.g. the sensor still at ±4 g) doubles every reading and makes the fall
// detector see impacts in ordinary movements.
#define SCALE_WINDOW_N          50      // 1 s of readings
#define SCALE_REST_SD_G         0.03f   // the window counts only if this still
#define SCALE_MIN_G             0.85f
#define SCALE_MAX_G             1.15f
#define SCALE_WARN_EVERY_MS     60000

static void scale_check(float mag_g, int64_t now_ms)
{
    static uint32_t n;
    static double sum, sum2;
    static bool reported_ok;
    static int64_t last_warn_ms = -SCALE_WARN_EVERY_MS;

    n++; sum += mag_g; sum2 += (double)mag_g * mag_g;
    if (n < SCALE_WINDOW_N) return;
    double mean = sum / n;
    double var = sum2 / n - mean * mean;
    double sd = var > 0 ? sqrt(var) : 0;
    n = 0; sum = sum2 = 0;
    if (sd > SCALE_REST_SD_G) return;           // moving: says nothing

    if (mean < SCALE_MIN_G || mean > SCALE_MAX_G) {
        if (now_ms - last_warn_ms >= SCALE_WARN_EVERY_MS) {
            ESP_LOGW(TAG, "En reposo se mide %.2f g (debería ser ~1 g): escala del "
                     "acelerómetro incorrecta, la detección de caídas no será fiable.", mean);
            last_warn_ms = now_ms;
        }
    } else if (!reported_ok) {
        ESP_LOGI(TAG, "Escala comprobada: %.2f g en reposo.", mean);
        reported_ok = true;
    }
}

static void log_fall_verdict(void)
{
    vm_fall_verdict_t v;
    if (!fall_detect_take_verdict(&v)) return;
#if FALL_LOG_CANDIDATES
    if (v.orient_deg < 0) {
        ESP_LOGI(TAG, "Posible caída -> %s | bajada %.1f m/s (mín %.2f g, %d ms < 0.6 g), "
                 "pico %.1f g, brusquedad %.1f g", fall_detect_result_str(v.result), v.descent_mps,
                 v.dip_min_g, v.dip_ms, v.peak_g, v.rise_g);
    } else {
        ESP_LOGI(TAG, "Posible caída -> %s | bajada %.1f m/s (mín %.2f g, %d ms < 0.6 g), "
                 "pico %.1f g, brusquedad %.1f g, giro %.0f°, postura nueva %.0f° (vs 1-5 s antes), "
                 "brazo %.0f° de la vertical, "
                 "movimiento %.2f g (media %.2f g), puntos %d/%d", fall_detect_result_str(v.result),
                 v.descent_mps, v.dip_min_g, v.dip_ms, v.peak_g, v.rise_g, v.orient_deg, v.back_deg,
                 v.arm_deg,
                 v.still_sd_g, v.still_mean_g, v.points, v.min_points);
    }
#endif
}

// ============================================================================
// ACCELEROMETER (Task 2): BMA423 at 50 Hz, read in 1 s batches from the
// sensor's FIFO (ACCEL_USE_FIFO) or one sample every ACCEL_READ_PERIOD_MS.
// Feeds the activity windows, the fall detector and the step count.
// ============================================================================

// ----------------------------------------------------------------------------
// One sample, whichever way it was read. t_ms = when it was measured (for the
// fall detector and the activity windows); now_ms = now (for the alert).
// ----------------------------------------------------------------------------
static uint32_t s_samples;

static void process_sample(int16_t x, int16_t y, int16_t z, int64_t t_ms, int64_t now_ms)
{
    s_samples++;
    if (s_samples % STATE_EVERY_N_SAMPLES == 0) vm_state_set_accel(x, y, z);
    activity_add_sample(x, y, z, t_ms);

    float gx = x / ACCEL_LSB_PER_G, gy = y / ACCEL_LSB_PER_G, gz = z / ACCEL_LSB_PER_G;
    scale_check(sqrtf(gx * gx + gy * gy + gz * gz), t_ms);

    vm_fall_info_t fall;
    if (fall_detect_add_sample(gx, gy, gz, t_ms, &fall)) {
        if (fall_alert_trigger(&fall, now_ms)) vm_display_wake();
    }
    log_fall_verdict();

    if (s_samples % STEPS_EVERY_N_SAMPLES == 0) steps_poll(now_ms);

#if ACCEL_LOG_EVERY_N_SAMPLES > 0
    // Debug level: hidden by default. To see it, call
    // esp_log_level_set("VitaMove_Accel", ESP_LOG_DEBUG) and make sure the
    // maximum log level in menuconfig includes Debug.
    if (s_samples % ACCEL_LOG_EVERY_N_SAMPLES == 0) {
        ESP_LOGD(TAG, "accel x=%d y=%d z=%d", x, y, z);
    }
#endif
}

#if ACCEL_USE_FIFO
// ----------------------------------------------------------------------------
// Batched reading: every ACCEL_FIFO_READ_MS all samples waiting in the sensor.
// Their times are rebuilt from a running sample clock (one every
// ACCEL_READ_PERIOD_MS), re-anchored to "the newest sample is now" when it
// drifts more than FIFO_RESYNC_MS (sensor clock vs ESP32 clock, or a gap).
// ----------------------------------------------------------------------------
#define FIFO_RESYNC_MS          200

static int16_t s_fifo[BMA423_FIFO_MAX_FRAMES][3];

static void fifo_loop(void)
{
    bool read_failing = false;
    int64_t t_next = -1;                // time of the next sample, -1 = unknown
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(ACCEL_FIFO_READ_MS));

        size_t n = 0;
        bool overflow = false;
        esp_err_t err = bma423_fifo_read(s_fifo, BMA423_FIFO_MAX_FRAMES, &n, &overflow);
        int64_t now_ms = esp_timer_get_time() / 1000;

        if (err != ESP_OK && n == 0) {
            if (!read_failing) {
                ESP_LOGW(TAG, "BMA423: fallo de lectura de la FIFO (%s).", esp_err_to_name(err));
                read_failing = true;
            }
            continue;
        }
        if (read_failing) {
            // Nothing was lost meanwhile: the samples waited in the FIFO
            // (unless it overflowed, handled below)
            ESP_LOGI(TAG, "BMA423: lectura recuperada.");
            read_failing = false;
        }
        if (overflow) {
            ESP_LOGW(TAG, "BMA423: FIFO llena, se perdieron muestras.");
            fall_detect_reset();
            t_next = -1;
        }
        if (n == 0) continue;

        // Newest sample ~now; the first one (n - 1) periods earlier
        int64_t first = now_ms - (int64_t)(n - 1) * ACCEL_READ_PERIOD_MS;
        if (t_next < 0) {
            t_next = first;
        } else if (first - t_next > FIFO_RESYNC_MS || t_next - first > FIFO_RESYNC_MS) {
            // Re-anchor, but never at or before the previous sample (the
            // detector expects increasing times)
            int64_t floor_ms = t_next - ACCEL_READ_PERIOD_MS + 1;
            t_next = first > floor_ms ? first : floor_ms;
        }
        for (size_t i = 0; i < n; i++) {
            process_sample(s_fifo[i][0], s_fifo[i][1], s_fifo[i][2],
                           t_next + (int64_t)i * ACCEL_READ_PERIOD_MS, now_ms);
        }
        t_next += (int64_t)n * ACCEL_READ_PERIOD_MS;
    }
}
#endif

void task_accelerometer(void *pvParameters)
{
    esp_err_t err = bma423_init(i2c_bus_0_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BMA423: fallo de inicialización (%s). Tarea detenida.", esp_err_to_name(err));
        vTaskDelete(NULL);
    }
    fall_detect_reset();

#if ACCEL_USE_FIFO
    if (bma423_fifo_enabled()) {
        ESP_LOGI(TAG, "BMA423 inicializado (±%dg, 100 Hz), muestras a 50 Hz guardadas en el "
                 "sensor y leídas cada %d ms. Detección de caídas activa (sensibilidad %d: "
                 "1 baja, 2 media, 3 alta).",
                 ACCEL_RANGE_G, ACCEL_FIFO_READ_MS, (int)fall_detect_get_sensitivity());
        fifo_loop();                    // does not return
    }
#endif
    ESP_LOGI(TAG, "BMA423 inicializado (±%dg, 100 Hz), lectura cada %d ms. "
             "Detección de caídas activa (sensibilidad %d: 1 baja, 2 media, 3 alta).",
             ACCEL_RANGE_G, ACCEL_READ_PERIOD_MS, (int)fall_detect_get_sensitivity());

    bool read_failing = false;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        int16_t x, y, z;
        err = bma423_read_accel(&x, &y, &z);

        if (err == ESP_OK) {
            if (read_failing) {
                ESP_LOGI(TAG, "BMA423: lectura recuperada.");
                read_failing = false;
                fall_detect_reset();
            }
            int64_t now_ms = esp_timer_get_time() / 1000;
            process_sample(x, y, z, now_ms, now_ms);
        } else if (!read_failing) {
            ESP_LOGW(TAG, "BMA423: fallo de lectura (%s).", esp_err_to_name(err));
            read_failing = true;
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(ACCEL_READ_PERIOD_MS));
    }
}
