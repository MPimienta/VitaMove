#pragma once

// ============================================================================
// PROJECT CONFIG
// No credentials here: this file is in a public repo.
//  - WiFi networks are entered from the phone (WiFi setup mode) and stored on
//    the watch. Optional preset networks for development go in secrets.h.
//  - The ThingsBoard device token (ACCESS_TOKEN) goes in secrets.h.
// secrets.h is git-ignored: copy secrets.example.h to secrets.h and fill it in.
// ============================================================================

#if __has_include("secrets.h")
#include "secrets.h"
#endif

#ifndef ACCESS_TOKEN
#error "Falta ACCESS_TOKEN: copia secrets.example.h a secrets.h y pon el token del dispositivo de ThingsBoard."
#endif


//TIME
#define TZ_SPAIN            "CET-1CEST,M3.5.0,M10.5.0/3"
#define LCD_H_RES           240
#define LCD_V_RES           240
#define DISPLAY_TIMEOUT_MS  10000

// ThingsBoard (MQTT)
#define THINGSBOARD_URI         "mqtt://eu.thingsboard.cloud"
#define THINGSBOARD_PORT        1883
#define TELEMETRY_TOPIC         "v1/devices/me/telemetry"
#define TELEMETRY_PERIOD_MS     30000   // one batch every 30 s
#define TELEMETRY_BATCH_MAX     20      // activity windows per MQTT message
#define TELEMETRY_MAX_MSGS_PER_CYCLE 6  // to empty a backlog after an outage
#define MQTT_OUT_BUFFER_SIZE    4096    // a full batch is ~3 KB of JSON
#define TELEMETRY_CMD_PENDING_MAX 16    // voice commands kept (RAM) while offline

// WiFi
#define WIFI_RETRIES_PER_NET    3

// OTA
#define CURRENT_FW_VERSION      "1.0.0"
#define VERSION_URL             "https://raw.githubusercontent.com/MPimienta/VitaMove/master/firmware/version.txt"
#define FIRMWARE_URL            "https://raw.githubusercontent.com/MPimienta/VitaMove/master/firmware/firmware.bin"

#define OTA_CHECK_PERIOD_MS     (6U * 60U * 60U * 1000U)   // every 6 horas

// Microphone (Task 3)
#define MIC_SAMPLE_RATE_HZ              16000
#define MIC_MAX_RECORD_MS               3000    // max duration of a recording
#define MIC_MIN_RECORD_MS               300     // shorter recordings are not recognised
#define MIC_SETTLE_MS                   50      // discarded audio of recording start
#define MIC_TAP_DEBOUNCE_MS             300     // taps closer than this are one tap
#define MIC_DMA_DESC_NUM                8       // 8 x 480 frames = 240 ms of audio
#define MIC_DMA_FRAME_NUM               480     //   buffered (default was ~90 ms)
#define MIC_TASK_STACK                  8192    // raise when the recogniser is added
#define MIC_DEBUG_AUTORECORD_PERIOD_MS  0       // >0: records only every N ms (to test without display)

// Speaker (MAX98357A)
#define SPK_SAMPLE_RATE_HZ              16000
#define SPEAKER_DEBUG_TEST_PERIOD_MS    10       // >0: plays 3 test tones every N ms
#define SPEAKER_DEBUG_VOLUME_PCT        50      // test volume (100 = ~1 W, very loud)

// Voice command feedback (motor)
#define VOICE_URGENT_QUEUE_WAIT_MS      200     // max wait for room in the queue (SOS only)
#define VIBE_SHORT_MS                   80
#define VIBE_LONG_MS                    400

#define ACCEL_READ_PERIOD_MS        100     // BMA423 period
#define ACCEL_LOG_EVERY_N_SAMPLES   10

// Activity windows (activity.c): readings summarised every ACTIVITY_WINDOW_MS
// and sent in batches with their own timestamp.
#define ACTIVITY_WINDOW_MS          10000   // one data point every 10 s
#define ACTIVITY_BUFFER_WINDOWS     360     // 1 h without connection (~14 KB)
// Activity level from ENMO (milli-g). Rough starting values for a wrist
// sensor; tune them with your own recordings.
#define ACTIVITY_LIGHT_MG           45
#define ACTIVITY_MODERATE_MG        100
#define ACTIVITY_VIGOROUS_MG        430
