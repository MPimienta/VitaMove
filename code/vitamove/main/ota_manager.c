#include "ota_manager.h"

#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "esp_crt_bundle.h"
#include "nvs.h"

#include "app_config.h"
#include "app_state.h"

static const char *TAG = "VitaMove_OTA";

// ============================================================================
// OTA (Task 1): validation/rollback, version check and update
// Requires CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y for the rollback part.
// ============================================================================

// A new image is confirmed once the network path to the OTA server works.
// If no network is available for this long, it is confirmed anyway so that a
// watch that is simply out of WiFi range does not roll back on its next reboot.
#define OTA_CONFIRM_FALLBACK_MS     (30LL * 60LL * 1000LL)
#define OTA_PENDING_RETRY_MS        60000   // retry period while awaiting confirmation

// First check: wait a little after WiFi connects (the first DNS lookups right
// after connecting often fail on this network: getaddrinfo() 202) and until
// the clock is set (TLS checks the certificate dates). A failed check is
// retried after 30 s, 1, 2, 4... min up to 30 min, instead of waiting the full
// OTA_CHECK_PERIOD_MS (6 h).
#define OTA_FIRST_CHECK_DELAY_MS    20000
#define OTA_CLOCK_WAIT_MAX_MS       60000
#define OTA_RETRY_MIN_MS            30000U
#define OTA_RETRY_MAX_MS            (30U * 60U * 1000U)
#define MIN_VALID_EPOCH_S           1704067200      // 2024-01-01: older = clock not set

#define OTA_NVS_NAMESPACE           "ota"
#define OTA_NVS_KEY_TARGET          "target"   // last version.txt value installed

static bool s_pending_verify = false;

static void ota_mark_valid(const char *reason)
{
    if (!s_pending_verify) return;
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ESP_LOGI(TAG, "OTA: firmware nuevo validado (%s).", reason);
    } else {
        ESP_LOGE(TAG, "OTA: no se pudo validar el firmware.");
    }
    s_pending_verify = false;
}

void ota_confirm_or_rollback(bool healthy)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK) return;
    if (state != ESP_OTA_IMG_PENDING_VERIFY) return;

    if (!healthy) {
        ESP_LOGE(TAG, "OTA: fallo crítico en el arranque, volviendo al firmware anterior.");
        esp_ota_mark_app_invalid_rollback_and_reboot();
        return;
    }
    // Healthy boot is not enough: task_ota confirms once WiFi + OTA server work
    s_pending_verify = true;
    ESP_LOGI(TAG, "OTA: firmware nuevo pendiente de validación (esperando red).");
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
    int n = (status == 200) ? esp_http_client_read(client, out, (int)len - 1) : -1;

    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (n <= 0) return ESP_FAIL;

    out[n] = '\0';
    while (n > 0 && isspace((unsigned char)out[n - 1])) out[--n] = '\0';
    return ESP_OK;
}

// NVS record of the last version.txt value that was installed
static bool nvs_get_target(char *out, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return false;
    size_t sz = len;
    esp_err_t err = nvs_get_str(h, OTA_NVS_KEY_TARGET, out, &sz);
    nvs_close(h);
    return err == ESP_OK;
}

static void nvs_set_target(const char *version)
{
    nvs_handle_t h;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, OTA_NVS_KEY_TARGET, version) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// Returns ESP_OK if the OTA server was reached (whether or not an update followed)
static esp_err_t ota_check_and_update(void)
{
    char remote[32];
    esp_err_t err = ota_fetch_remote_version(remote, sizeof(remote));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "OTA: no se pudo consultar la versión remota (%s).", esp_err_to_name(err));
        return err;
    }

    // Network + TLS + server work: the running image is good. This must happen
    // before any update, since an image pending verification cannot start an OTA.
    ota_mark_valid("red y servidor OTA verificados");

    ESP_LOGI(TAG, "OTA: versión actual %s, remota %s", CURRENT_FW_VERSION, remote);
    if (!version_is_newer(remote, CURRENT_FW_VERSION)) return ESP_OK;

    // Loop guard: this version was already installed, yet the firmware still
    // reports an older CURRENT_FW_VERSION (not bumped in the build) or the
    // update was rolled back. Installing it again would loop forever.
    char last_target[32];
    if (nvs_get_target(last_target, sizeof(last_target)) && strcmp(last_target, remote) == 0) {
        ESP_LOGE(TAG, "OTA: la versión %s ya se instaló, pero el firmware sigue informando %s "
                      "(¿CURRENT_FW_VERSION sin actualizar o rollback?). No se reinstala.",
                 remote, CURRENT_FW_VERSION);
        return ESP_OK;
    }

    ESP_LOGI(TAG, "OTA: descargando nueva versión...");
    esp_http_client_config_t http_cfg = {
        .url = FIRMWARE_URL,
        .timeout_ms = 15000,
        .keep_alive_enable = true,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    esp_https_ota_config_t ota_cfg = { .http_config = &http_cfg };

    err = esp_https_ota(&ota_cfg);
    if (err == ESP_OK) {
        nvs_set_target(remote);
        ESP_LOGI(TAG, "OTA: actualización correcta, reiniciando.");
        esp_restart();
    } else {
        ESP_LOGE(TAG, "OTA: fallo en la actualización (%s).", esp_err_to_name(err));
    }
    return ESP_OK;
}

static bool confirm_fallback_reached(void)
{
    return esp_timer_get_time() / 1000 >= OTA_CONFIRM_FALLBACK_MS;
}

// Before the first check: let DNS settle and wait (up to a minute) for the
// clock, set by the RTC or SNTP
static void wait_until_ready(void)
{
    vTaskDelay(pdMS_TO_TICKS(OTA_FIRST_CHECK_DELAY_MS));
    for (int waited = 0; time(NULL) < MIN_VALID_EPOCH_S && waited < OTA_CLOCK_WAIT_MAX_MS; waited += 5000) {
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void task_ota(void *pvParameters)
{
    (void)pvParameters;
    bool first = true;
    uint32_t retry_ms = OTA_RETRY_MIN_MS;
    while (1) {
        // While awaiting confirmation, wake up periodically to apply the fallback
        TickType_t wait = s_pending_verify ? pdMS_TO_TICKS(OTA_PENDING_RETRY_MS) : portMAX_DELAY;
        EventBits_t bits = xEventGroupWaitBits(g_events, WIFI_CONNECTED_BIT,
                                               pdFALSE, pdTRUE, wait);
        if (!(bits & WIFI_CONNECTED_BIT)) {
            if (s_pending_verify && confirm_fallback_reached()) {
                ota_mark_valid("sin red, pero estable 30 min");
            }
            continue;
        }
        if (first) {
            wait_until_ready();
            first = false;
        }

        // First connection: check on start; afterwards every OTA_CHECK_PERIOD_MS
        esp_err_t err = ota_check_and_update();
        if (err != ESP_OK && s_pending_verify && confirm_fallback_reached()) {
            ota_mark_valid("servidor OTA inaccesible, pero estable 30 min");
        }

        uint32_t next_ms;
        if (err == ESP_OK) {
            retry_ms = OTA_RETRY_MIN_MS;
            next_ms = OTA_CHECK_PERIOD_MS;
        } else {
            next_ms = retry_ms;
            retry_ms = (retry_ms * 2 > OTA_RETRY_MAX_MS) ? OTA_RETRY_MAX_MS : retry_ms * 2;
            ESP_LOGI(TAG, "OTA: nuevo intento en %u s.", (unsigned)(next_ms / 1000));
        }
        if (s_pending_verify && next_ms > OTA_PENDING_RETRY_MS) next_ms = OTA_PENDING_RETRY_MS;
        vTaskDelay(pdMS_TO_TICKS(next_ms));
    }
}
