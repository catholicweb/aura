// Auracast (LE Audio broadcast source) output.
//
// DONE here: audio source -> LC3 frames, paced by the capture ring, with timing stats.
// STUBBED: backend_start()/backend_send(): extended + periodic advertising with the BASE,
// Public Broadcast Announcement, BIG creation and ISO data path. They need the S31's
// LE Audio API, which is unknown until we can build against ESP-IDF 6.1 (see
// docs/auracast-notes.md).
#include "out_auracast.h"
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lc3_enc.h"

static const char *TAG = "auracast";

typedef struct {
    big_profile_t prof;
    audio_source_t *src;
    lc3_enc_t *enc;
} big_ctx_t;

// ---- BLE backend (TODO on the board) ----------------------------------------
static esp_err_t backend_start(const big_ctx_t *c)
{
    // TODO: set up advertising set: Broadcast Audio Announcement (0x1852) with Broadcast_ID,
    //       Public Broadcast Announcement (0x1856), Broadcast Name; periodic adv with BASE
    //       (codec LC3, sample rate, frame duration, octets, language, Program_Info);
    //       create BIG with c->prof (rtn, max transport latency, phy, encryption, PD).
    (void)c;
    ESP_LOGW(TAG, "BLE backend not implemented: encoding only, nothing is transmitted");
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t backend_send(const big_ctx_t *c, const uint8_t *sdu, size_t len, uint32_t seq)
{
    // TODO: ISO data path write for the BIS (timestamp = seq * frame_us once synced).
    (void)c; (void)sdu; (void)len; (void)seq;
    return ESP_ERR_NOT_SUPPORTED;
}

// ---- Encoder task -----------------------------------------------------------
static void big_task(void *arg)
{
    big_ctx_t *c = arg;
    const size_t n = lc3_enc_frame_samples(c->enc);
    int16_t *pcm = malloc(n * sizeof(int16_t));
    uint8_t *sdu = malloc(c->prof.octets_per_frame);
    if (!pcm || !sdu) {
        ESP_LOGE(TAG, "no memory");
        vTaskDelete(NULL);
    }

    uint32_t seq = 0, frames = 0, errors = 0;
    int64_t enc_us_sum = 0, enc_us_max = 0, t_log = esp_timer_get_time();
    for (;;) {
        size_t have = 0;
        while (have < n) have += audio_source_read(c->src, pcm + have, n - have, 100);

        size_t len = 0;
        int64_t t0 = esp_timer_get_time();
        esp_err_t e = lc3_enc_encode(c->enc, pcm, sdu, c->prof.octets_per_frame, &len);
        int64_t dt = esp_timer_get_time() - t0;
        if (e == ESP_OK) {
            frames++;
            enc_us_sum += dt;
            if (dt > enc_us_max) enc_us_max = dt;
            backend_send(c, sdu, len, seq);
        } else {
            errors++;
        }
        seq++;

        if (esp_timer_get_time() - t_log >= 5000000) {
            ESP_LOGI(TAG, "'%s': %u frames, %u errors, encode avg %u us / max %u us (budget %u us)",
                     c->prof.name, (unsigned)frames, (unsigned)errors,
                     (unsigned)(frames ? enc_us_sum / frames : 0), (unsigned)enc_us_max,
                     (unsigned)c->prof.frame_us);
            frames = errors = 0;
            enc_us_sum = enc_us_max = 0;
            t_log = esp_timer_get_time();
        }
    }
}

esp_err_t out_auracast_start(const big_profile_t *profile, audio_source_t *src)
{
    if (!profile || !src) return ESP_ERR_INVALID_ARG;
    if (src->sample_rate != profile->sample_rate) {
        ESP_LOGE(TAG, "source is %u Hz but BIG needs %u Hz (no resampler yet)",
                 (unsigned)src->sample_rate, (unsigned)profile->sample_rate);
        return ESP_ERR_INVALID_ARG;
    }
    big_ctx_t *c = calloc(1, sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    c->prof = *profile;
    c->src = src;

    lc3_enc_cfg_t ec = {
        .sample_rate = profile->sample_rate,
        .frame_us = profile->frame_us,
        .octets_per_frame = profile->octets_per_frame,
    };
    esp_err_t e = lc3_enc_create(&ec, &c->enc);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "LC3 encoder unavailable: %s (set AB_LC3_BACKEND)", esp_err_to_name(e));
        free(c);
        return e;
    }
    backend_start(c);   // failure is tolerated: dry run
    if (xTaskCreate(big_task, "big", 6144, c, 9, NULL) != pdPASS) {
        lc3_enc_destroy(c->enc);
        free(c);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t out_auracast_start_default(audio_source_t *src)
{
    // Provisional values (LC3 48 kHz / 10 ms / 100 octets, BAP-style QoS). Phase 4 replaces
    // this with presets; all of it still has to be validated against the JBL Flip 7.
    big_profile_t p = {
        .source_index = 0,
        .sample_rate = 48000,
        .frame_us = 10000,
        .octets_per_frame = 100,
        .rtn = 4,
        .max_transport_latency_ms = 65,
        .presentation_delay_us = 40000,
        .phy = BIG_PHY_2M,
        .tx_power_dbm = 127,
        .encrypted = false,
    };
    strlcpy(p.name, CONFIG_AB_AURACAST_NAME, sizeof(p.name));
    strlcpy(p.language, CONFIG_AB_AURACAST_LANG, sizeof(p.language));
    return out_auracast_start(&p, src);
}
