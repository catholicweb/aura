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
#include "auracast_adv.h"
#include "esp_mac.h"
#include "lc3_enc.h"

static const char *TAG = "auracast";
static int s_next_big;

typedef struct {
    big_profile_t prof;
    audio_source_t *src;
    lc3_enc_t *enc;
    int reader;
    int big_idx;
} big_ctx_t;

// ---- BLE backend (TODO on the board) ----------------------------------------
static esp_err_t backend_start(const big_ctx_t *c)
{
    // TODO: set up advertising set: Broadcast Audio Announcement (0x1852) with Broadcast_ID,
    //       Public Broadcast Announcement (0x1856), Broadcast Name; periodic adv with BASE
    //       (codec LC3, sample rate, frame duration, octets, language, Program_Info);
    //       create BIG with c->prof (rtn, max transport latency, phy, encryption, PD).
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_BT);
    uint32_t id = c->prof.broadcast_id ? c->prof.broadcast_id
                                       : auracast_broadcast_id(mac, (uint8_t)c->big_idx);
    const auracast_adv_cfg_t ac = {
        .jbl_compat = c->prof.jbl_compat,
        .company_id = CONFIG_AB_AURACAST_JBL_COMPANY_ID,
        .zero_bytes = CONFIG_AB_AURACAST_JBL_ZERO_BYTES,
        .tail = CONFIG_AB_AURACAST_JBL_TAG,
        .appearance = true,
    };
    uint8_t adv[255], base[255];
    size_t adv_n = auracast_build_ext_adv(&c->prof, id, &ac, adv, sizeof(adv));
    size_t base_n = auracast_build_base(&c->prof, base, sizeof(base));
    if (!adv_n || !base_n) {
        ESP_LOGE(TAG, "'%s': cannot build advertising data", c->prof.name);
        return ESP_ERR_INVALID_ARG;
    }
    ESP_LOGI(TAG, "'%s': broadcast id 0x%06x, ext adv %u bytes, BASE %u bytes", c->prof.name,
             (unsigned)id, (unsigned)adv_n, (unsigned)base_n);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, adv, adv_n, ESP_LOG_INFO);   // compare with test/host output
    // TODO: hand adv (extended advertising) and the BASE to ESP-BLE-AUDIO / ESP-BLE-ISO.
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
        while (have < n) have += audio_source_read(c->src, c->reader, pcm + have, n - have, 100);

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
    c->big_idx = s_next_big++;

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
    c->reader = audio_source_add_reader(src, 100);
    if (c->reader < 0) {
        lc3_enc_destroy(c->enc);
        free(c);
        return ESP_ERR_NO_MEM;
    }
    backend_start(c);   // failure is tolerated: dry run
    // The LC3 encoder may use SIMD routines, which only exist on core 1 of the S31.
    if (xTaskCreatePinnedToCore(big_task, "big", 6144, c, 9, NULL, CONFIG_AB_LC3_CORE) != pdPASS) {
        lc3_enc_destroy(c->enc);
        free(c);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
