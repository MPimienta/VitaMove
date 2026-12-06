#pragma once

#include <stdbool.h>
#include "esp_err.h"

// ============================================================================
// WIFI SETUP PORTAL: web form + captive DNS on the watch's own access point.
// The access point itself (SSID, password, APSTA mode) is managed by wifi_manager.
// ============================================================================

#define WIFI_PORTAL_IP_STR  "192.168.4.1"   // default SoftAP address in ESP-IDF

// Called from the HTTP server task when the user submits valid credentials.
// Must return quickly (copy the strings and defer the work).
typedef void (*wifi_portal_submit_cb_t)(const char *ssid, const char *pass);

// Starts the web server and DNS responder. 'notice' (may be NULL) is shown at
// the top of the page, e.g. "No se pudo conectar a 'Casa'".
esp_err_t wifi_portal_start(wifi_portal_submit_cb_t on_submit, const char *notice);

// Stops both. Never call it from inside an HTTP handler.
void wifi_portal_stop(void);

bool wifi_portal_running(void);
