#pragma once
// NimBLE host bring-up + extended/periodic advertising helper for Auracast sources.
// Derived from the ESP-IDF v6.1 esp_ble_audio examples (Apache-2.0), reduced to a
// broadcaster-only host. With CONFIG_AB_CFG_GATT it also registers the config GATT service
// (cfg_gatt.c, bonding) before the host starts.
#include <stdint.h>
#include "esp_err.h"

// Brings up controller + NimBLE host + ESP-BLE-AUDIO common layer. Idempotent.
// Must run after nvs_flash_init(). WiFi may already be running (software coexistence).
esp_err_t ble_host_start(void);

// esp_ble_audio_common_start(NULL), once: commits the GATT table (ble_gatts_start). Idempotent. Services must be
// added before it (cfg_gatt_add_services does that in ble_host_start); a second commit would drop them.
esp_err_t ble_host_audio_start(void);

// Starts a non-connectable extended advertising set `handle` with periodic advertising.
//   ext_data / per_data: complete AD structures (length-type-value).
//   tx_power_dbm: 127 = controller default.
// Must be called after esp_ble_audio_common_start().
esp_err_t ble_host_adv_start(uint8_t handle, uint8_t sid, const uint8_t *ext_data, size_t ext_len,
                             const uint8_t *per_data, size_t per_len, int8_t tx_power_dbm);
esp_err_t ble_host_adv_stop(uint8_t handle);
