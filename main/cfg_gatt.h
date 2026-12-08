#pragma once
#include "esp_err.h"

// GATT server for the web controller (docs/index.html, protocol in docs/gatt-config.md).
//   cfg_gatt_init():         security settings + registration log. ble_host_start() calls it before the host starts.
//   cfg_gatt_add_services(): adds the GATT service. ble_host_start() calls it right after the BLE Audio library's
//                            init (the library rebuilds the GATT table, so earlier additions would be lost).
//   cfg_gatt_start():        starts the connectable advertising. Call it after the audio/Auracast bring-up.
esp_err_t cfg_gatt_init(void);
esp_err_t cfg_gatt_add_services(void);
esp_err_t cfg_gatt_start(void);
