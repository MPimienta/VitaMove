#pragma once

#include <stdbool.h>

// Call once at boot. If the running image is pending verification:
//  - healthy == false -> roll back to the previous firmware immediately
//  - healthy == true  -> stays pending; task_ota confirms it once WiFi and the
//                        OTA server are reachable (or after 30 min without network)
void ota_confirm_or_rollback(bool healthy);

// Periodic check for updates (also confirms a pending image)
void task_ota(void *pvParameters);
