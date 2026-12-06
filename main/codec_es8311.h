#pragma once
#include <stdint.h>
#include "esp_err.h"

// Configures the ES8311 (I2C control) for ADC capture: mic -> I2S. The codec is an I2S slave
// that needs MCLK, so call this AFTER the I2S channel is enabled.
// addr is the esp_codec_dev style 8-bit address (0x30 = 7-bit 0x18).
esp_err_t codec_es8311_start(int sda, int scl, int addr, uint32_t sample_rate, int mic_gain_db);
