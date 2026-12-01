#pragma once

#include "esp_err.h"

// Init WiFi (STA) with priorities: home = 1, hotspot = 2
esp_err_t wifi_init(void);
