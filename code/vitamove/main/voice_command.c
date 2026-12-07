#include "voice_command.h"

#include <string.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "app_config.h"
#include "app_state.h"
#include "board_config.h"

static const char *TAG = "VitaMove_Voice";

static const char *CMD_NAMES[VOICE_CMD_COUNT] = {
    [VOICE_CMD_NONE]            = "none",
    [VOICE_CMD_HELP]            = "help",
    [VOICE_CMD_OK]              = "ok",
    [VOICE_CMD_MEDICATION_TAKEN] = "medication_taken",
    [VOICE_CMD_SNOOZE]          = "snooze",
    [VOICE_CMD_STOP]            = "stop",
};

const char *voice_command_name(voice_cmd_t cmd)
{
    if ((int)cmd < 0 || cmd >= VOICE_CMD_COUNT) return "unknown";
    return CMD_NAMES[cmd];
}

voice_cmd_t voice_recognize(const int16_t *pcm, size_t n_samples)
{
    // TODO: Reconocedor de comandos. Debe devolver el ID de comando.
    // Note: a real recogniser needs more stack than now (MIC_TASK_STACK).
    (void)pcm;
    (void)n_samples;
    ESP_LOGW(TAG, "Reconocimiento de voz aún no implementado.");
    return VOICE_CMD_NONE;
}

// Feedback for the user, who may not be looking at the screen.
// Runs in the mic task, so blocking for a few hundred ms is fine.
static void vibrate(int pulses, int on_ms)
{
    for (int i = 0; i < pulses; i++) {
        gpio_set_level(MOTOR_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(on_ms));
        gpio_set_level(MOTOR_PIN, 0);
        if (i < pulses - 1) vTaskDelay(pdMS_TO_TICKS(on_ms));
    }
}

void voice_dispatch(voice_cmd_t cmd)
{
    if (cmd == VOICE_CMD_NONE) {
#if MIC_DEBUG_AUTORECORD_PERIOD_MS == 0
        vibrate(1, VIBE_LONG_MS);                    // not understood
#endif
        // (no buzz in auto-record test mode: most test recordings are silence)
        return;
    }

    vm_command_t msg = { 0 };
    strlcpy(msg.cmd, voice_command_name(cmd), sizeof(msg.cmd));
    msg.uptime_ms = esp_timer_get_time() / 1000;    // when it was said
    msg.urgent = (cmd == VOICE_CMD_HELP);

    // SOS goes to the front of the queue and may wait a little for room;
    // other commands never block the mic task.
    BaseType_t ok = msg.urgent
        ? xQueueSendToFront(g_cmd_queue, &msg, pdMS_TO_TICKS(VOICE_URGENT_QUEUE_WAIT_MS))
        : xQueueSendToBack(g_cmd_queue, &msg, 0);

    if (ok != pdTRUE) {
        ESP_LOGE(TAG, "Cola de comandos llena, se descarta '%s'.", msg.cmd);
        vibrate(3, VIBE_SHORT_MS);                   // error: try again
        return;
    }

    // Wake the telemetry task now instead of waiting for its next cycle
    xEventGroupSetBits(g_events, CMD_PENDING_BIT);
    ESP_LOGI(TAG, "Comando '%s' encolado.", msg.cmd);
    vibrate(msg.urgent ? 2 : 1, VIBE_SHORT_MS);      // accepted

    // TODO: acciones locales según el comando (silenciar/posponer alarma, etc.)
}
