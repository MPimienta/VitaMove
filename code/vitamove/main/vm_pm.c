#include "vm_pm.h"

#include <stdio.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"

#include "app_config.h"

#if CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif

static const char *TAG = "VitaMove_PM";

#if CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_lock_nosleep = NULL;     // screen on: no light sleep
static esp_pm_lock_handle_t s_lock_apb = NULL;         // screen on: APB at 80 MHz
static bool s_light_sleep = false;
static bool s_screen_on = false;

#if VM_PM_PROFILE_LOG_MS > 0
// Needs CONFIG_PM_PROFILING: how long each lock was held and how long the CPU
// spent at each frequency and in light sleep since boot
static void profile_cb(void *arg)
{
    (void)arg;
    esp_pm_dump_locks(stdout);
}
#endif
#endif

void vm_pm_init(void)
{
#if CONFIG_PM_ENABLE
    esp_pm_config_t cfg = {
        .max_freq_mhz = VM_PM_MAX_MHZ,
        .min_freq_mhz = VM_PM_MIN_MHZ,
        .light_sleep_enable = VM_PM_LIGHT_SLEEP != 0,
    };
    esp_err_t err = esp_pm_configure(&cfg);
    if (err == ESP_ERR_NOT_SUPPORTED && cfg.light_sleep_enable) {
        // Light sleep needs CONFIG_FREERTOS_USE_TICKLESS_IDLE: keep at least
        // the frequency scaling
        ESP_LOGW(TAG, "Light sleep no disponible: activa configUSE_TICKLESS_IDLE en menuconfig "
                 "(FreeRTOS > Kernel). Solo se ajusta la frecuencia.");
        cfg.light_sleep_enable = false;
        err = esp_pm_configure(&cfg);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_pm_configure falló (%s): el procesador no ahorrará energía.",
                 esp_err_to_name(err));
        return;
    }
    s_light_sleep = cfg.light_sleep_enable;

    if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "screen_on", &s_lock_nosleep) != ESP_OK ||
        esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "screen_apb", &s_lock_apb) != ESP_OK) {
        ESP_LOGE(TAG, "No se pudieron crear los bloqueos de energía de la pantalla.");
    }
    ESP_LOGI(TAG, "Gestión de energía activa: CPU %d-%d MHz, light sleep %s.",
             VM_PM_MIN_MHZ, VM_PM_MAX_MHZ, s_light_sleep ? "sí (pantalla apagada)" : "no");

#if VM_PM_PROFILE_LOG_MS > 0
    static esp_timer_handle_t t;
    const esp_timer_create_args_t args = { .callback = profile_cb, .name = "pm_profile" };
    if (esp_timer_create(&args, &t) == ESP_OK) {
        esp_timer_start_periodic(t, (uint64_t)VM_PM_PROFILE_LOG_MS * 1000ULL);
    }
#endif
#else
    ESP_LOGW(TAG, "Gestión de energía desactivada (CONFIG_PM_ENABLE): el procesador "
             "no duerme. Ver vm_pm.h para activarla.");
#endif
}

void vm_pm_screen_on(bool on)
{
#if CONFIG_PM_ENABLE
    if (on == s_screen_on) return;
    s_screen_on = on;
    if (on) {
        if (s_lock_nosleep) esp_pm_lock_acquire(s_lock_nosleep);
        if (s_lock_apb) esp_pm_lock_acquire(s_lock_apb);
    } else {
        if (s_lock_apb) esp_pm_lock_release(s_lock_apb);
        if (s_lock_nosleep) esp_pm_lock_release(s_lock_nosleep);
    }
#else
    (void)on;
#endif
}

bool vm_pm_light_sleep_enabled(void)
{
#if CONFIG_PM_ENABLE
    return s_light_sleep;
#else
    return false;
#endif
}
