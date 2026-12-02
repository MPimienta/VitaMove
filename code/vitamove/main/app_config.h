#pragma once

// ============================================================================
// PROJECT CONFIG
// ============================================================================


//TIME 
#define TZ_SPAIN            "CET-1CEST,M3.5.0,M10.5.0/3"
#define LCD_H_RES           240
#define LCD_V_RES           240
#define DISPLAY_TIMEOUT_MS  10000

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

#define ACCEL_READ_PERIOD_MS        100     // BMA423 period
#define ACCEL_LOG_EVERY_N_SAMPLES   10

