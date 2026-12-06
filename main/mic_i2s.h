#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "audio_in.h"

typedef struct {
    int pin_clk;          // I2S: BCLK, PDM: CLK. -1 = unset
    int pin_ws;           // I2S only. -1 = unset
    int pin_din;          // data in. -1 = unset
    bool pdm;             // PDM MEMS instead of I2S MEMS
    bool right_channel;   // I2S mic wired to the right slot (L/R pin high)
    bool es8311;          // mic behind an ES8311 codec: needs MCLK + I2C setup
    int pin_mclk;         // -1 = unused
    int i2c_sda, i2c_scl; // codec control bus
    int codec_addr;       // esp_codec_dev style 8-bit address
    int gain_db;          // codec mic gain
    int rshift;           // I2S 32-bit slot -> int16: right shift (16 = top 16 bits)
    uint32_t sample_rate;
    uint32_t frame_ms;    // capture chunk size
    uint32_t ring_ms;
} mic_i2s_cfg_t;

// Returns ESP_ERR_INVALID_STATE if the pins are not configured yet.
esp_err_t mic_i2s_create(const mic_i2s_cfg_t *cfg, audio_source_t **out);
