#pragma once

// ============================================================================
// PROJECT CONFIG
// ============================================================================

// ThingsBoard (MQTT)
#define THINGSBOARD_URI         "mqtt://eu.thingsboard.cloud"
#define THINGSBOARD_PORT        1883
#define ACCESS_TOKEN            "rYqpdzYL5OiOXWl3NZoO"
#define TELEMETRY_TOPIC         "v1/devices/me/telemetry"
#define TELEMETRY_PERIOD_MS     30000

// WiFi: priority 1 = home, prioriry 2 = hotspot
#define WIFI_SSID_HOME          "SBC"
#define WIFI_PASS_HOME          "SBCwifi$"
#define WIFI_SSID_HOTSPOT       "PLACEHOLDER"
#define WIFI_PASS_HOTSPOT       "PLACEHOLDER"
#define WIFI_RETRIES_PER_NET    3

// OTA
#define CURRENT_FW_VERSION      "1.0.0"
#define VERSION_URL             "https://raw.githubusercontent.com/MPimienta/VitaMove/master/firmware/version.txt"
#define FIRMWARE_URL            "https://raw.githubusercontent.com/MPimienta/VitaMove/master/firmware/firmware.bin"

#define OTA_CHECK_PERIOD_MS     (6U * 60U * 60U * 1000U)   // every 6 horas
                                                           
// Microphone (Task 3)
#define MIC_SAMPLE_RATE_HZ              16000
#define MIC_MAX_RECORD_MS               3000    // max duration of a recording
#define MIC_SETTLE_MS                   50      // discarded audio of recording start
#define MIC_DEBUG_AUTORECORD_PERIOD_MS  0       // >0: records only every N ms (to test without display)
                                                
                                                
                                                
