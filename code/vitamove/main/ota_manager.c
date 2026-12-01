#include "ota_manager.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "esp_crt_bundle.h"

#include "app_config.h"
#include "app_state.h"

static const char *TAG = "VitaMove_Main";

// ============================================================================
// OTA (Task 1): validation/rollback, version check and update
// ============================================================================

// If recently updated firmware starts OK, confirm, else rollback
// Requires CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
void ota_confirm_or_rollback(bool healthy)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK) return;
    if (state != ESP_OTA_IMG_PENDING_VERIFY) return;

    if (healthy) {
        ESP_LOGI(TAG, "OTA: firmware nuevo validado.");
        esp_ota_mark_app_valid_cancel_rollback();
    } else {
        ESP_LOGE(TAG, "OTA: fallo crítico en el arranque, volviendo al firmware anterior.");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

static bool version_is_newer(const char *remote, const char *local)
{
    int r[3] = {0}, l[3] = {0};
    if (sscanf(remote, "%d.%d.%d", &r[0], &r[1], &r[2]) != 3) return false;
    if (sscanf(local,  "%d.%d.%d", &l[0], &l[1], &l[2]) != 3) return false;
    for (int i = 0; i < 3; i++) {
        if (r[i] != l[i]) return r[i] > l[i];
    }
    return false;
}

static esp_err_t ota_fetch_remote_version(char *out, size_t len)
{
    esp_http_client_config_t cfg = {
        .url = VERSION_URL,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return ESP_FAIL;

    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return err;
    }

    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    int n = (status == 200) ? esp_http_client_read(client, out, len - 1) : -1;

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (n <= 0) return ESP_FAIL;

    out[n] = '\0';
    while (n > 0 && isspace((unsigned char)out[n - 1])) out[--n] = '\0';
    return ESP_OK;
}

static void ota_check_and_update(void)
{
    char remote[32];
    if (ota_fetch_remote_version(remote, sizeof(remote)) != ESP_OK) {
        ESP_LOGW(TAG, "OTA: no se pudo consultar la versión remota.");
        return;
    }
    ESP_LOGI(TAG, "OTA: versión actual %s, remota %s", CURRENT_FW_VERSION, remote);

    if (!version_is_newer(remote, CURRENT_FW_VERSION)) return;

    ESP_LOGI(TAG, "OTA: descargando nueva versión...");
    esp_http_client_config_t http_cfg = {
        .url = FIRMWARE_URL,
        .timeout_ms = 15000,
        .keep_alive_enable = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_https_ota_config_t ota_cfg = { .http_config = &http_cfg };

    esp_err_t err = esp_https_ota(&ota_cfg);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "OTA: actualización correcta, reiniciando.");
        esp_restart();
    } else {
        ESP_LOGE(TAG, "OTA: fallo en la actualización (%s).", esp_err_to_name(err));
    }
}

void task_ota(void *pvParameters)
{
    while (1) {
        // Wait for WiFi.
        // When connecting for the first time, check on start
        xEventGroupWaitBits(g_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
        ota_check_and_update();
        vTaskDelay(pdMS_TO_TICKS(OTA_CHECK_PERIOD_MS));
    }
}
