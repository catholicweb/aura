#pragma once
#include "audio_in.h"
#include "big_profile.h"

// Two phases, because ESP-BLE-AUDIO wants every broadcast source created before
// esp_ble_audio_common_start():
//   1. out_auracast_start() per BIG: LC3 encoder + BAP broadcast source (no radio yet).
//   2. out_auracast_go() once: starts the audio layer, then advertising + BIG + encoder task
//      of every BIG created in phase 1.
// If the BLE side fails, `CONFIG_AB_AURACAST_DRY_RUN=y` keeps encoding without transmitting.
esp_err_t out_auracast_start(const big_profile_t *profile, audio_source_t *src);
esp_err_t out_auracast_go(void);

// Number of BIGs the Bluetooth stack was built for (CONFIG_BT_BAP_BROADCAST_SRC_COUNT).
int out_auracast_max_bigs(void);
