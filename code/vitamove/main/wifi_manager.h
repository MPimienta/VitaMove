#pragma once

#include <stdbool.h>
#include "esp_err.h"

// ============================================================================
// GESTIÓN DE WIFI (PRIORIDAD MULTI-RED, MODO CONFIGURACIÓN Y SINCRONIZACIÓN SNTP)
// ============================================================================

/**
 * @brief Inicializa WiFi en modo STA. Orden de redes: la guardada desde el móvil
 *        (NVS), WIFI_SSID_HOME y WIFI_SSID_HOTSPOT. Si ninguna conecta, abre el
 *        modo configuración (red "VitaMove-XXXX" + página web) en lugar de
 *        reintentar indefinidamente. Sincroniza la hora por SNTP al conectar.
 */
esp_err_t wifi_init(void);

/**
 * @brief Devuelve true si hay conexión WiFi activa con IP asignada.
 */
bool wifi_is_connected(void);

/**
 * @brief Cierra el modo configuración si está abierto y vuelve a probar las redes
 *        desde la de mayor prioridad.
 */
void wifi_force_reconnect(void);

/**
 * @brief Abre el modo configuración a petición (p. ej. desde un botón en pantalla),
 *        aunque haya conexión.
 */
void wifi_open_setup_portal(void);

/**
 * @brief Devuelve true mientras el modo configuración está abierto.
 */
bool wifi_setup_active(void);
