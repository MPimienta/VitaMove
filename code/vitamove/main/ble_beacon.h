#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ============================================================================
// BLE PROXIMITY BEACON
//
// The watch sends short Bluetooth LE bursts (BLE_BEACON_BURST_MS every
// BLE_BEACON_PERIOD_MS, app_config.h) so the phone app can tell that the
// watch is near the phone: the phone's location is then the watch's.
// Broadcast only (nobody connects). Between bursts the Bluetooth controller is
// switched off, so the processor sleeps as before.
//
// Advertising data (legacy, non-connectable ADV_NONCONN_IND, 17 bytes):
//   02 01 04                       flags: LE only
//   0D FF                          manufacturer specific data, 13 bytes:
//     FF FF                        company ID 0xFFFF (test/internal use)
//     56 4D                        "VM"
//     01                           format version
//     i0 i1 i2 i3                  watch ID (see ble_beacon_id)
//     bb                           battery % (0..100), 0xFF = unknown
//     ff                           bit0 charging, bit1 fall alert active,
//                                  bit2 WiFi connected
//     cc                           burst counter (wraps at 256)
// Full specification for the app: "VitaMove – baliza BLE" (Claude Doc) and
// claude/ble_beacon_notes.md in the project.
// ============================================================================

#define BLE_BEACON_COMPANY_ID   0xFFFF
#define BLE_BEACON_MAGIC_0      0x56    // 'V'
#define BLE_BEACON_MAGIC_1      0x4D    // 'M'
#define BLE_BEACON_VERSION      0x01
#define BLE_BEACON_ADV_LEN      17

#define BLE_BEACON_FLAG_CHARGING    0x01
#define BLE_BEACON_FLAG_FALL        0x02
#define BLE_BEACON_FLAG_WIFI        0x04

// Watch ID: 4 bytes from the chip's MAC address, fixed for each watch.
// As text: 8 uppercase hex digits ("A1B2C3D4"), sent to ThingsBoard as the
// client attribute "ble_id" so the app knows which beacon is its watch.
void ble_beacon_id(uint8_t id[4]);
void ble_beacon_id_str(char out[9]);

// Builds the advertising data (exposed for tests)
size_t ble_beacon_build_adv(uint8_t out[31], const uint8_t id[4], int battery_pct,
                            uint8_t flags, uint8_t counter);

// FreeRTOS task (replaces the BLE_Task placeholder)
void task_ble_beacon(void *pvParameters);
