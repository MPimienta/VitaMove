#include "voice_command.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"

#include "app_state.h"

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
    (void)pcm;
    (void)n_samples;
    ESP_LOGW(TAG, "Reconocimiento de voz aún no implementado.");
    return VOICE_CMD_NONE;
}

void voice_dispatch(voice_cmd_t cmd)
{
    if (cmd == VOICE_CMD_NONE) return;

    vm_command_t msg = { 0 };
    strlcpy(msg.cmd, voice_command_name(cmd), sizeof(msg.cmd));

    if (xQueueSend(g_cmd_queue, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Cola de comandos llena, se descarta '%s'.", msg.cmd);
    } else {
        ESP_LOGI(TAG, "Comando '%s' encolado.", msg.cmd);
    }

    // TODO: acciones locales según el comando (silenciar/posponer alarma,
    // vibración de confirmación, etc.)
}
