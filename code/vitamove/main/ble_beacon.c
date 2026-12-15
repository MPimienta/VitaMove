#include "ble_beacon.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "app_config.h"
#include "app_state.h"
#include "fall_alert.h"

#if CONFIG_BT_ENABLED
#include "esp_bt.h"
#endif

static const char *TAG = "VitaMove_BLE";

// ----------------------------------------------------------------------------
// Advertising data
// ----------------------------------------------------------------------------
void ble_beacon_id(uint8_t id[4])
{
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_BT);
    memcpy(id, mac + 2, 4);
}

void ble_beacon_id_str(char out[9])
{
    uint8_t id[4];
    ble_beacon_id(id);
    snprintf(out, 9, "%02X%02X%02X%02X", id[0], id[1], id[2], id[3]);
}

size_t ble_beacon_build_adv(uint8_t out[31], const uint8_t id[4], int battery_pct,
                            uint8_t flags, uint8_t counter)
{
    size_t n = 0;
    out[n++] = 0x02; out[n++] = 0x01; out[n++] = 0x04;         // flags: LE only
    out[n++] = 0x0D; out[n++] = 0xFF;                          // manufacturer data, 13 bytes
    out[n++] = BLE_BEACON_COMPANY_ID & 0xFF;
    out[n++] = BLE_BEACON_COMPANY_ID >> 8;
    out[n++] = BLE_BEACON_MAGIC_0;
    out[n++] = BLE_BEACON_MAGIC_1;
    out[n++] = BLE_BEACON_VERSION;
    memcpy(out + n, id, 4); n += 4;
    out[n++] = (battery_pct >= 0 && battery_pct <= 100) ? (uint8_t)battery_pct : 0xFF;
    out[n++] = flags;
    out[n++] = counter;
    memset(out + n, 0, 31 - n);
    return n;
}

static uint8_t current_flags(int *battery_pct)
{
    vm_state_t s = vm_state_get();
    *battery_pct = s.battery_valid ? s.battery_pct : -1;
    uint8_t f = 0;
    if (s.charging) f |= BLE_BEACON_FLAG_CHARGING;
    if (s.wifi_connected) f |= BLE_BEACON_FLAG_WIFI;
    vm_fall_status_t fs;
    fall_alert_get(&fs, esp_timer_get_time() / 1000);
    if (fs.state != VM_FALL_IDLE) f |= BLE_BEACON_FLAG_FALL;
    return f;
}

#if CONFIG_BT_ENABLED && BLE_BEACON_ENABLED
// ----------------------------------------------------------------------------
// Bluetooth controller through VHCI (raw HCI commands, no Bluetooth host
// stack: broadcasting needs only three commands, and this keeps flash and RAM
// use small). Needs in menuconfig: Bluetooth on, host "Disabled / controller
// only" (CONFIG_BT_CONTROLLER_ONLY), controller mode "BLE only".
// ----------------------------------------------------------------------------
#define HCI_COMMAND_PKT         0x01
#define HCI_EVENT_PKT           0x04
#define HCI_EV_CMD_COMPLETE     0x0E
#define OP_RESET                0x0C03
#define OP_LE_SET_ADV_PARAM     0x2006
#define OP_LE_SET_ADV_DATA      0x2008
#define OP_LE_SET_ADV_ENABLE    0x200A
#define ADV_NONCONN_IND         0x03
#define HCI_TIMEOUT_MS          200

static SemaphoreHandle_t s_cmd_done;
static bool s_ctrl_on;
static volatile uint16_t s_done_opcode;
static volatile uint8_t  s_done_status;

static void vhci_send_available(void) {}

static int vhci_recv(uint8_t *data, uint16_t len)
{
    // Command Complete: 04 0E plen ncmd op_lo op_hi status ...
    if (len >= 7 && data[0] == HCI_EVENT_PKT && data[1] == HCI_EV_CMD_COMPLETE) {
        s_done_opcode = (uint16_t)(data[4] | (data[5] << 8));
        s_done_status = data[6];
        if (s_cmd_done) xSemaphoreGive(s_cmd_done);
    }
    return 0;
}

static const esp_vhci_host_callback_t s_vhci_cb = {
    .notify_host_send_available = vhci_send_available,
    .notify_host_recv = vhci_recv,
};

static esp_err_t hci_cmd(uint16_t opcode, const uint8_t *params, uint8_t plen)
{
    uint8_t pkt[4 + 32];
    if (plen > 32) return ESP_ERR_INVALID_SIZE;
    pkt[0] = HCI_COMMAND_PKT;
    pkt[1] = opcode & 0xFF;
    pkt[2] = opcode >> 8;
    pkt[3] = plen;
    if (plen) memcpy(pkt + 4, params, plen);

    for (int i = 0; i < 20 && !esp_vhci_host_check_send_available(); i++) vTaskDelay(1);
    xSemaphoreTake(s_cmd_done, 0);                  // drop a stale completion
    esp_vhci_host_send_packet(pkt, 4 + plen);
    if (xSemaphoreTake(s_cmd_done, pdMS_TO_TICKS(HCI_TIMEOUT_MS)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (s_done_opcode != opcode) return ESP_ERR_INVALID_RESPONSE;
    return s_done_status == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t burst_start(uint8_t counter)
{
    esp_err_t err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK) return err;
    s_ctrl_on = true;

    uint16_t itv = (uint16_t)(BLE_BEACON_ADV_INTERVAL_MS * 1000 / 625);   // 0.625 ms units
    const uint8_t param[15] = {
        itv & 0xFF, itv >> 8, itv & 0xFF, itv >> 8,   // min = max interval
        ADV_NONCONN_IND, 0x00,                          // non-connectable, public address
        0x00, 0, 0, 0, 0, 0, 0,                         // peer address (unused)
        0x07, 0x00,                                     // channels 37-39, no filter
    };
    uint8_t id[4], data[32];
    ble_beacon_id(id);
    int pct;
    uint8_t flags = current_flags(&pct);
    data[0] = (uint8_t)ble_beacon_build_adv(data + 1, id, pct, flags, counter);
    const uint8_t on = 1;

    err = hci_cmd(OP_RESET, NULL, 0);
    if (err == ESP_OK) err = hci_cmd(OP_LE_SET_ADV_PARAM, param, sizeof(param));
    if (err == ESP_OK) err = hci_cmd(OP_LE_SET_ADV_DATA, data, 32);
    if (err == ESP_OK) err = hci_cmd(OP_LE_SET_ADV_ENABLE, &on, 1);
    return err;
}

static void burst_stop(void)
{
    if (!s_ctrl_on) return;
    s_ctrl_on = false;
    const uint8_t off = 0;
    hci_cmd(OP_LE_SET_ADV_ENABLE, &off, 1);
    esp_bt_controller_disable();                    // radio off: normal light sleep again
}

static esp_err_t controller_setup(void)
{
    // Only BLE: give the Classic Bluetooth memory back to the heap
    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_bt_controller_init(&cfg);
    if (err != ESP_OK) return err;
    s_cmd_done = xSemaphoreCreateBinary();
    if (!s_cmd_done) return ESP_ERR_NO_MEM;
    return esp_vhci_host_register_callback(&s_vhci_cb);
}
#endif

// ----------------------------------------------------------------------------
// Task: one burst every BLE_BEACON_PERIOD_MS
// ----------------------------------------------------------------------------
void task_ble_beacon(void *pvParameters)
{
    (void)pvParameters;
#if CONFIG_BT_ENABLED && BLE_BEACON_ENABLED
    esp_err_t err = controller_setup();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth no disponible (%s): sin baliza de proximidad.", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    char id[9];
    ble_beacon_id_str(id);
    ESP_LOGI(TAG, "Baliza BLE activa: ID %s, %d ms cada %d ms.", id,
             BLE_BEACON_BURST_MS, BLE_BEACON_PERIOD_MS);

    uint8_t counter = 0;
    bool failing = false;
    TickType_t last = xTaskGetTickCount();
    while (1) {
        err = burst_start(counter);
        if (err == ESP_OK) {
            if (failing) ESP_LOGI(TAG, "Baliza BLE recuperada.");
            failing = false;
            vTaskDelay(pdMS_TO_TICKS(BLE_BEACON_BURST_MS));
        } else if (!failing) {
            ESP_LOGW(TAG, "No se pudo emitir la baliza (%s).", esp_err_to_name(err));
            failing = true;
        }
        burst_stop();
        counter++;
        vTaskDelayUntil(&last, pdMS_TO_TICKS(BLE_BEACON_PERIOD_MS));
    }
#else
    ESP_LOGW(TAG, "Baliza BLE desactivada (BLE_BEACON_ENABLED o Bluetooth en menuconfig).");
    vTaskDelete(NULL);
#endif
}
