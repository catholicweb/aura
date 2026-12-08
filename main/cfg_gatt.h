#pragma once
#include "esp_err.h"

// GATT server for the web controller (docs/index.html, protocol in docs/gatt-config.md).
// NimBLE wants services registered before the host starts, so two steps:
//   cfg_gatt_init():  services + security settings. ble_host_start() calls it, do not call it yourself.
//   cfg_gatt_start(): starts the connectable advertising. Call it after the audio/Auracast bring-up.
esp_err_t cfg_gatt_init(void);
esp_err_t cfg_gatt_start(void);
