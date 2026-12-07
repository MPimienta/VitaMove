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

// Acts on the recognised command: queues it for the telemetry task (HELP
// first), wakes that task, and vibrates so the user knows the result:
// 1 short = sent, 2 short = SOS sent, 1 long = not understood, 3 short = error.
void voice_dispatch(voice_cmd_t cmd);
