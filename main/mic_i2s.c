// On-board microphone over I2S (standard, 32-bit slot) or PDM, mono.
// Written against the ESP-IDF 5.x channel API (driver/i2s_std.h, driver/i2s_pdm.h).
// NOT verified on the ESP32-S31 yet: PDM gpio_cfg field names and DMA limits may need tweaks.
#include "mic_i2s.h"
#include "codec_es8311.h"
#include <stdlib.h>
#include <string.h>
#include "driver/i2s_std.h"
#include "soc/soc_caps.h"
#if SOC_I2S_SUPPORTS_PDM_RX
#include "driver/i2s_pdm.h"
#endif
#include "esp_log.h"
#include "freertos/task.h"

static const char *TAG = "mic_i2s";

#define DMA_FRAME_MS 5
#define DMA_DESC_NUM 4

typedef struct {
    audio_source_t src;
    mic_i2s_cfg_t cfg;
    i2s_chan_handle_t rx;
    volatile bool run;
    size_t frames;       // samples per chunk
    size_t bytes_per_sample;
    size_t slots;        // I2S slots per frame in the buffer: 2 (std, stereo) or 1 (PDM)
    void *raw;
    int16_t *pcm;
} mic_t;

static void cap_task(void *arg)
{
    mic_t *m = arg;
    while (m->run) {
        size_t got = 0;
        esp_err_t e = i2s_channel_read(m->rx, m->raw, m->frames * m->bytes_per_sample * m->slots,
                                       &got, 1000);
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "read: %s", esp_err_to_name(e));
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        size_t n = got / (m->bytes_per_sample * m->slots);   // whole frames
        if (m->cfg.pdm) {
            audio_source_push(&m->src, (const int16_t *)m->raw, n);
        } else {
            // Standard I2S is read as STEREO (L,R,L,R...) and one slot is picked here. Reading it
            // as "mono" gave twice the sample rate (96 kHz for a 48 kHz clock) on the S31.
            const int32_t *r = m->raw;
            const size_t pick = m->cfg.right_channel ? 1 : 0;
            for (size_t i = 0; i < n; i++) {
                int32_t v = r[i * 2 + pick] >> m->cfg.rshift;
                if (v > 32767) v = 32767;
                if (v < -32768) v = -32768;
                m->pcm[i] = (int16_t)v;
            }
            audio_source_push(&m->src, m->pcm, n);
        }
    }
    vTaskDelete(NULL);
}

static esp_err_t mic_start(audio_source_t *s)
{
    mic_t *m = s->ctx;
    esp_err_t e = i2s_channel_enable(m->rx);
    if (e != ESP_OK) return e;
    if (m->cfg.es8311) {   // MCLK is running now: configure the codec
        e = codec_es8311_start(m->cfg.i2c_sda, m->cfg.i2c_scl, m->cfg.codec_addr,
                               m->cfg.sample_rate, m->cfg.gain_db);
        if (e != ESP_OK) {
            i2s_channel_disable(m->rx);
            return e;
        }
    }
    m->run = true;
    if (xTaskCreatePinnedToCore(cap_task, "mic_cap", 4096, m, 10, NULL, 0) != pdPASS) {   // core 0: LC3/SIMD uses core 1
        m->run = false;
        i2s_channel_disable(m->rx);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static void mic_stop(audio_source_t *s)
{
    mic_t *m = s->ctx;
    m->run = false;
    vTaskDelay(pdMS_TO_TICKS(50));
    i2s_channel_disable(m->rx);
}

static const audio_source_ops_t s_ops = { .start = mic_start, .stop = mic_stop };

esp_err_t mic_i2s_create(const mic_i2s_cfg_t *cfg, audio_source_t **out)
{
    if (cfg->pin_din < 0 || cfg->pin_clk < 0 || (!cfg->pdm && cfg->pin_ws < 0)) {
        ESP_LOGW(TAG, "mic pins not set (Kconfig AB_MIC_PIN_*), skipping");
        return ESP_ERR_INVALID_STATE;
    }

    mic_t *m = calloc(1, sizeof(*m));
    if (!m) return ESP_ERR_NO_MEM;
    m->cfg = *cfg;
    m->frames = (size_t)cfg->sample_rate * cfg->frame_ms / 1000;
    m->bytes_per_sample = cfg->pdm ? sizeof(int16_t) : sizeof(int32_t);
    m->slots = cfg->pdm ? 1 : 2;
    m->raw = malloc(m->frames * m->bytes_per_sample * m->slots);
    m->pcm = malloc(m->frames * sizeof(int16_t));
    if (!m->raw || !m->pcm) goto nomem;

    esp_err_t err = audio_source_init(&m->src, cfg->pdm ? "mic-pdm" : (cfg->es8311 ? "mic-es8311" : "mic-i2s"), cfg->sample_rate,
                                      cfg->ring_ms, &s_ops, m);
    if (err != ESP_OK) goto fail;
    m->src.capture_latency_us = (cfg->frame_ms + DMA_FRAME_MS) * 1000;

    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    cc.dma_desc_num = DMA_DESC_NUM;
    cc.dma_frame_num = cfg->sample_rate * DMA_FRAME_MS / 1000;
    err = i2s_new_channel(&cc, NULL, &m->rx);
    if (err != ESP_OK) goto fail;

    if (cfg->pdm) {
#if SOC_I2S_SUPPORTS_PDM_RX
        i2s_pdm_rx_config_t pdm = {
            .clk_cfg = I2S_PDM_RX_CLK_DEFAULT_CONFIG(cfg->sample_rate),
            .slot_cfg = I2S_PDM_RX_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
            .gpio_cfg = {
                .clk = cfg->pin_clk,
                .din = cfg->pin_din,
                .invert_flags = { .clk_inv = false },
            },
        };
        err = i2s_channel_init_pdm_rx_mode(m->rx, &pdm);
#else
        ESP_LOGE(TAG, "this chip has no PDM RX in the SOC caps");
        err = ESP_ERR_NOT_SUPPORTED;
#endif
    } else {
        i2s_std_config_t std = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(cfg->sample_rate),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {
                .mclk = cfg->pin_mclk >= 0 ? cfg->pin_mclk : I2S_GPIO_UNUSED,
                .bclk = cfg->pin_clk,
                .ws = cfg->pin_ws,
                .dout = I2S_GPIO_UNUSED,
                .din = cfg->pin_din,
            },
        };
        // Left/right selection is done in cap_task (right_channel), both slots are received.
        err = i2s_channel_init_std_mode(m->rx, &std);
    }
    if (err != ESP_OK) {
        i2s_del_channel(m->rx);
        goto fail;
    }

    *out = &m->src;
    return ESP_OK;

nomem:
    err = ESP_ERR_NO_MEM;
fail:
    ESP_LOGE(TAG, "init failed: %s", esp_err_to_name(err));
    free(m->raw);
    free(m->pcm);
    free(m);
    return err;
}
