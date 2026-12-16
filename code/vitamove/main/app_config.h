#pragma once

// ============================================================================
// PROJECT CONFIG
// No WiFi passwords here: networks are entered from the phone (WiFi setup
// mode) and stored on the watch. For development, optional preset networks
// go in secrets.h (git-ignored, see secrets.example.h).
// ============================================================================


//TIME
#define TZ_SPAIN            "CET-1CEST,M3.5.0,M10.5.0/3"
#define LCD_H_RES           240
#define LCD_V_RES           240
#define DISPLAY_TIMEOUT_MS  15000   // elderly users read more slowly
// Screen power saving (display.c): the backlight dims before switching off,
// so the user can tell it is about to go dark (a touch brings it back)
#define DISPLAY_DIM_AFTER_MS        10000
#define DISPLAY_BRIGHTNESS_PCT      70      // normal
#define DISPLAY_ALERT_BRIGHTNESS_PCT 100    // falls, reminders, "¿Sigues?"
#define DISPLAY_DIM_BRIGHTNESS_PCT  20
// LVGL draw buffers: (1 or 2) x 240 x lines x 2 bytes of internal DMA RAM.
// One buffer of 20 lines (9.6 KB) instead of two of 40 (38 KB): internal RAM
// is short with Bluetooth on. Drawing waits for each SPI transfer, which is
// not noticeable on this screen.
#define DISPLAY_BUF_LINES           20
#define DISPLAY_DOUBLE_BUFFER       0

// ThingsBoard (MQTT)
// MQTT over TLS (port 8883, server certificate checked with the ESP-IDF
// certificate bundle) so the device token and the caregiver's settings don't
// travel in clear text. 0 = plain MQTT on 1883 (old behaviour).
#define THINGSBOARD_MQTT_TLS    1
#if THINGSBOARD_MQTT_TLS
#define THINGSBOARD_URI         "mqtts://mqtt.eu.thingsboard.cloud"   // host in ThingsBoard's MQTT docs
#define THINGSBOARD_PORT        8883
#else
#define THINGSBOARD_URI         "mqtt://eu.thingsboard.cloud"
#define THINGSBOARD_PORT        1883
#endif

// The device access token is NOT in the source code (the repository is
// public): it goes in secrets.h, which git ignores. Copy secrets.example.h to
// secrets.h and put the token there.
#if defined(__has_include)
  #if __has_include("secrets.h")
    #include "secrets.h"
  #endif
#endif
#ifndef ACCESS_TOKEN
  #error "Falta ACCESS_TOKEN: copia secrets.example.h a secrets.h y pon el token del dispositivo de ThingsBoard."
#endif
#define TELEMETRY_TOPIC         "v1/devices/me/telemetry"
#define TELEMETRY_PERIOD_MS     300000  // status + activity every 5 min (on battery)
#define TELEMETRY_PERIOD_USB_MS 30000   // every 30 s while on the charger (battery is not an issue)
// Events (reminder answers, activity start/stop, finished days) are not kept
// for the cycle: they go out within ~2 s (TELEMETRY_EVENT_POLL_MS). Falls are
// sent at once, as before. Keep ThingsBoard's device inactivity timeout above
// TELEMETRY_PERIOD_MS (its default, 10 min, is fine).
#define TELEMETRY_EVENT_POLL_MS 2000
#define TELEMETRY_BATCH_MAX     20      // activity windows per MQTT message
#define TELEMETRY_MAX_MSGS_PER_CYCLE 6  // to empty a backlog after an outage
#define MQTT_OUT_BUFFER_SIZE    4096    // a full batch is ~3 KB of JSON

// Processor power management (vm_pm.c). Needs CONFIG_PM_ENABLE and
// CONFIG_FREERTOS_USE_TICKLESS_IDLE in menuconfig; without them the watch
// runs as before (always awake at full speed).
#define VM_PM_MAX_MHZ               160     // = CPU frequency in menuconfig
#define VM_PM_MIN_MHZ               40      // crystal frequency (lowest allowed)
#define VM_PM_LIGHT_SLEEP           1       // 0 = only frequency scaling, never sleep
#define VM_PM_PROFILE_LOG_MS        0       // >0: print PM locks/sleep time this often
                                            // (time figures need CONFIG_PM_PROFILING)

// BLE proximity beacon (ble_beacon.c): short bursts so the phone app knows
// the watch is near (its location is then the watch's). Needs Bluetooth on in
// menuconfig, host "controller only", controller mode "BLE only".
#define BLE_BEACON_ENABLED          1
#define BLE_BEACON_PERIOD_MS        30000   // one burst every 30 s
#define BLE_BEACON_BURST_MS         3000    // radio on for 3 s
#define BLE_BEACON_ADV_INTERVAL_MS  100     // one advertisement every 100 ms during a burst

// WiFi
#define WIFI_RETRIES_PER_NET    3
// WiFi power save (wifi_manager.c): 1 = maximum (the radio wakes every
// WIFI_LISTEN_INTERVAL beacons, ~0.3 s; data from ThingsBoard may arrive that
// much later, what the watch sends is not delayed); 0 = minimum (every DTIM
// beacon, as before). Off in setup mode (the phone needs the access point awake).
#define WIFI_POWER_SAVE_MAX     1
#define WIFI_LISTEN_INTERVAL    3

// OTA
#define CURRENT_FW_VERSION      "1.0.0"
#define VERSION_URL             "https://raw.githubusercontent.com/MPimienta/VitaMove/master/firmware/version.txt"
#define FIRMWARE_URL            "https://raw.githubusercontent.com/MPimienta/VitaMove/master/firmware/firmware.bin"

#define OTA_CHECK_PERIOD_MS     (6U * 60U * 60U * 1000U)   // every 6 horas

// Accelerometer (BMA423, 100 Hz internally). 50 readings/s so short impacts
// are not missed; ±8 g so a fall's impact is not clipped (at ±2 g it was).
#define ACCEL_READ_PERIOD_MS        20      // 50 Hz
#define ACCEL_RANGE_G               8       // 2, 4, 8 or 16
#define ACCEL_LSB_PER_G             (2048.0f / ACCEL_RANGE_G)   // 12-bit data
#define ACCEL_LOG_EVERY_N_SAMPLES   50      // debug log once per second
// FIFO batching: the BMA423 keeps the 50 Hz samples (up to ~3.4 s) and the
// task reads them all every ACCEL_FIFO_READ_MS, so the ESP32 wakes once a
// second instead of 50 times (needed for light sleep later). Fall detection
// sees the same samples, up to ACCEL_FIFO_READ_MS later. 0 = old behaviour
// (one read every ACCEL_READ_PERIOD_MS); it is also used automatically if the
// FIFO can't be set up.
#ifndef ACCEL_USE_FIFO
#define ACCEL_USE_FIFO              1
#endif
#define ACCEL_FIFO_READ_MS          1000

// Fall detection (fall_detect.c). The thresholds are grouped in three presets
// (table at the top of fall_detect.c):
//   1 = LOW     fewer false alarms, may miss soft falls
//   2 = MEDIUM  default
//   3 = HIGH    catches more, more false alarms (close to the first version)
#define FALL_SENSITIVITY            2
// Sensor axis that runs along the forearm (0 = X, 1 = Y; -1 disables the
// "arm hanging down" check). Check it: arm hanging relaxed by your side, the
// telemetry value of that axis (accel_x or accel_y) must be close to ±256.
#define FALL_FOREARM_AXIS           1
#define FALL_ARM_DOWN_DEG           25.0f   // forearm this close to vertical = hanging
#define FALL_SETTLE_MS              1000    // ignored after the impact (bounces)
#define FALL_LOG_CANDIDATES         1       // log every candidate (for tuning)

// Fall alert (fall_alert.c)
#define FALL_ASK_MS                 60000   // "¿Te has caído?" before sending help
#define FALL_ASK_VIBE_EVERY_MS      5000    // vibration burst while asking
#define FALL_COOLDOWN_MS            20000   // after "Estoy bien", ignore new detections

// Activity windows (activity.c): readings summarised every ACTIVITY_WINDOW_MS
// and sent in batches with their own timestamp.
#define ACTIVITY_WINDOW_MS          10000   // one data point every 10 s
#define ACTIVITY_BUFFER_WINDOWS     360     // 1 h without connection (~14 KB)
// Activity level from ENMO (milli-g). Rough starting values for a wrist
// sensor; tune them with your own recordings.
#define ACTIVITY_LIGHT_MG           45
#define ACTIVITY_MODERATE_MG        100
#define ACTIVITY_VIGOROUS_MG        430
