#pragma once
#include "audio_in.h"
#include "big_profile.h"

// Starts one BIG: source -> LC3 -> BIS. Returns ESP_ERR_NOT_SUPPORTED if no LC3 backend.
// The BLE/ISO side is still a stub (see out_auracast.c): until it is filled in on the
// real board, frames are encoded and counted but not transmitted ("dry run").
// Several BIGs can share one source (each gets its own reader ring).
esp_err_t out_auracast_start(const big_profile_t *profile, audio_source_t *src);
