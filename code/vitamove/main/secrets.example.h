#pragma once

// ============================================================================
// CREDENTIALS (never committed)
//
// 1. Copy this file to "secrets.h" in the same folder.
// 2. Put the ThingsBoard device token in ACCESS_TOKEN (required: the build
//    stops with an error without it).
// 3. Optional preset WiFi networks the watch tries before the one saved from
//    the phone. Leave a network out (or delete its lines) if not needed.
// 4. secrets.h must NOT be committed: add this line to the repo's .gitignore
//        code/vitamove/main/secrets.h
// ============================================================================

// ThingsBoard: Devices > your device > Copy access token
#define ACCESS_TOKEN            "YOUR_DEVICE_ACCESS_TOKEN"

#define WIFI_SSID_HOME          "MyHomeNetwork"
#define WIFI_PASS_HOME          "my-password"

#define WIFI_SSID_HOTSPOT       "MyPhoneHotspot"
#define WIFI_PASS_HOTSPOT       "hotspot-password"
