// ES8311 codec control through Espressif's esp_codec_dev (I2C only; the audio data path is the
// I2S channel opened in mic_i2s.c). Unverified on the ESP32-S31: written against the
// esp_codec_dev API from memory, so names/fields may need small fixes at the first build.
#include "codec_es8311.h"
#include "driver/i2c_master.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"

static const char *TAG = "codec_es8311";

esp_err_t codec_es8311_start(int sda, int scl, int addr, uint32_t sample_rate, int mic_gain_db)
{
    static bool done;
    if (done) return ESP_OK;

    i2c_master_bus_config_t bc = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t e = i2c_new_master_bus(&bc, &bus);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "i2c bus: %s", esp_err_to_name(e));
        return e;
    }

    audio_codec_i2c_cfg_t ic = { .port = I2C_NUM_0, .addr = (uint8_t)addr, .bus_handle = bus };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&ic);
    const audio_codec_gpio_if_t *gpio = audio_codec_new_gpio();
    if (!ctrl || !gpio) {
        ESP_LOGE(TAG, "codec control interface failed (wrong I2C pins/address?)");
        return ESP_FAIL;
    }

    es8311_codec_cfg_t ec = {
        .ctrl_if = ctrl,
        .gpio_if = gpio,
        .codec_mode = ESP_CODEC_DEV_TYPE_IN,   // capture only; the speaker amp stays off
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
        .pa_pin = -1,
    };
    const audio_codec_if_t *codec = es8311_codec_new(&ec);
    if (!codec) {
        ESP_LOGE(TAG, "ES8311 not found on the I2C bus");
        return ESP_FAIL;
    }

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 1,
        .sample_rate = sample_rate,
        .mclk_multiple = 256,
    };
    if (codec->set_fs(codec, &fs) != ESP_CODEC_DEV_OK ||
        codec->enable(codec, true) != ESP_CODEC_DEV_OK ||
        codec->set_mic_gain(codec, (float)mic_gain_db) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "ES8311 configuration failed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "ES8311 ready: %u Hz, mic gain %d dB", (unsigned)sample_rate, mic_gain_db);
    done = true;
    return ESP_OK;
}
