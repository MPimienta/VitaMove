#pragma once

#include <stdint.h>
#include <stddef.h>

// Voice commands (PROVISIONAL, needs to be defined)
typedef enum {
    VOICE_CMD_NONE = 0,         // nothing recognized / noise
    VOICE_CMD_HELP,             // "ayuda":  aviso urgente (SOS) a los cuidadores
    VOICE_CMD_OK,               // "estoy bien": check-in
    VOICE_CMD_MEDICATION_TAKEN, // "pastilla": medicación tomada
    VOICE_CMD_SNOOZE,           // "luego":   posponer la alarma
    VOICE_CMD_STOP,             // "parar":   silenciar la alarma
    VOICE_CMD_COUNT
} voice_cmd_t;

// Text command ID (The one sent in telemetry)
const char *voice_command_name(voice_cmd_t cmd);

// Identifies the command in a PCM audio (16 bits mono)
// Returns VOICE_CMD_NONE if nothing recognized
voice_cmd_t voice_recognize(const int16_t *pcm, size_t n_samples);

// Associates the action to the recognized command (as of now, only enqueues is
// for the telemetry task to send it)
void voice_dispatch(voice_cmd_t cmd);
