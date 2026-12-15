idf_component_register(SRCS "vitamove.c" "app_state.c" "hw_init.c" "pmu.c" "power_management.c" "battery_model.c" "wifi_manager.c" "wifi_portal.c" "portal_util.c" "ota_manager.c" "telemetry.c" "accelerometer.c" "activity.c" "activity_catalog.c" "activity_session.c" "reminders.c" "fall_detect.c" "fall_alert.c" "bma423.c" "bma423_feature_config.c" "steps.c" "rtc.c" "display.c" "display_ui.c" "vibration.c" "vm_pm.c" "ble_beacon.c"
                         "vm_font_clock_72.c" "vm_font_text_24.c" "vm_font_text_16.c" "vm_font_icons_28.c"
                    INCLUDE_DIRS "."
                    REQUIRES freertos esp_timer esp_event esp_netif esp_wifi nvs_flash
                             esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_driver_spi esp_driver_ledc
                             esp_lcd bt
                             esp_http_client esp_https_ota app_update
                             esp_http_server lwip
                             spiffs
                             esp-tls esp_pm esp_hw_support)
