#pragma once

#include <stdbool.h>
#include "esp_err.h"

// ============================================================================
// GESTIÓN DE WIFI (PRIORIDAD MULTI-RED, RECONEXIÓN Y SINCRONIZACIÓN SNTP)
// ============================================================================

/**
 * @brief Inicializa WiFi en modo STA con lista de redes priorizadas,
 *        temporizador de reconexión automática y sincronización horaria SNTP.
 */
esp_err_t wifi_init(void);

/**
 * @brief Devuelve true si hay conexión WiFi activa con IP asignada.
 */
bool wifi_is_connected(void);

/**
 * @brief Reinicia la búsqueda desde la red de mayor prioridad (índice 0).
 */
void wifi_force_reconnect(void);
