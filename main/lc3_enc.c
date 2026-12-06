// LC3 encoder wrapper. Backends:
//  - none:   returns ESP_ERR_NOT_SUPPORTED (default until we know what the S31 stack offers)
//  - liblc3: Google/Android liblc3 (Apache-2.0). Needs a component that provides "lc3.h"
//            (add it via main/idf_component.yml or components/liblc3) — NOT added yet.
#include "lc3_enc.h"
#include <stdlib.h>
#include "sdkconfig.h"

#if CONFIG_AB_LC3_ESP_AUDIO_CODEC
// Espressif esp_audio_codec: LC3 with SIMD optimizations on the S31. The SIMD routines only run on
// core 1, so the task calling lc3_enc_encode() must be pinned there (out_auracast.c does it).
// Written from the component docs; the config field names are unverified until the first build.
#include <stdbool.h>
#include "esp_audio_enc.h"
#include "esp_audio_enc_default.h"
#include "esp_lc3_enc.h"

struct lc3_enc {
    esp_audio_enc_handle_t h;
    int in_size;    // bytes of PCM per frame
    int out_size;
};

esp_err_t lc3_enc_create(const lc3_enc_cfg_t *cfg, lc3_enc_t **out)
{
    static bool registered;
    if (!registered) {
        if (esp_audio_enc_register_default() != ESP_AUDIO_ERR_OK) return ESP_FAIL;
        registered = true;
    }
    struct lc3_enc *e = calloc(1, sizeof(*e));
    if (!e) return ESP_ERR_NO_MEM;

    esp_lc3_enc_config_t lc = {
        .sample_rate = cfg->sample_rate,
        .bits_per_sample = 16,
        .channel = 1,
        .frame_dms = cfg->frame_us / 100,   // 75 or 100 (decimilliseconds)
        .nbyte = cfg->octets_per_frame,
        .is_cbr = true,
        .len_prefixed = false,
    };
    esp_audio_enc_config_t ec = { .type = ESP_AUDIO_TYPE_LC3, .cfg = &lc, .cfg_sz = sizeof(lc) };
    if (esp_audio_enc_open(&ec, &e->h) != ESP_AUDIO_ERR_OK) {
        free(e);
        return ESP_ERR_INVALID_ARG;
    }
    esp_audio_enc_get_frame_size(e->h, &e->in_size, &e->out_size);
    *out = e;
    return ESP_OK;
}

size_t lc3_enc_frame_samples(const lc3_enc_t *e)
{
    return (size_t)e->in_size / sizeof(int16_t);
}

esp_err_t lc3_enc_encode(lc3_enc_t *e, const int16_t *pcm, uint8_t *out, size_t out_cap,
                         size_t *out_len)
{
    esp_audio_enc_in_frame_t in = { .buffer = (uint8_t *)pcm, .len = (uint32_t)e->in_size };
    esp_audio_enc_out_frame_t o = { .buffer = out, .len = (uint32_t)out_cap };
    if (esp_audio_enc_process(e->h, &in, &o) != ESP_AUDIO_ERR_OK) return ESP_FAIL;
    *out_len = o.encoded_bytes;
    return ESP_OK;
}

void lc3_enc_destroy(lc3_enc_t *e)
{
    if (!e) return;
    esp_audio_enc_close(e->h);
    free(e);
}

#elif CONFIG_AB_LC3_LIBLC3
#include "lc3.h"

struct lc3_enc {
    lc3_encoder_t h;
    void *mem;
    lc3_enc_cfg_t cfg;
};

esp_err_t lc3_enc_create(const lc3_enc_cfg_t *cfg, lc3_enc_t **out)
{
    struct lc3_enc *e = calloc(1, sizeof(*e));
    if (!e) return ESP_ERR_NO_MEM;
    e->cfg = *cfg;
    e->mem = malloc(lc3_encoder_size(cfg->frame_us, cfg->sample_rate));
    if (!e->mem) {
        free(e);
        return ESP_ERR_NO_MEM;
    }
    e->h = lc3_setup_encoder(cfg->frame_us, cfg->sample_rate, 0, e->mem);
    if (!e->h) {
        free(e->mem);
        free(e);
        return ESP_ERR_INVALID_ARG;
    }
    *out = e;
    return ESP_OK;
}

size_t lc3_enc_frame_samples(const lc3_enc_t *e)
{
    return lc3_frame_samples(e->cfg.frame_us, e->cfg.sample_rate);
}

esp_err_t lc3_enc_encode(lc3_enc_t *e, const int16_t *pcm, uint8_t *out, size_t out_cap,
                         size_t *out_len)
{
    if (out_cap < e->cfg.octets_per_frame) return ESP_ERR_INVALID_SIZE;
    if (lc3_encode(e->h, LC3_PCM_FORMAT_S16, pcm, 1, e->cfg.octets_per_frame, out) != 0)
        return ESP_FAIL;
    *out_len = e->cfg.octets_per_frame;
    return ESP_OK;
}

void lc3_enc_destroy(lc3_enc_t *e)
{
    if (!e) return;
    free(e->mem);
    free(e);
}

#else  // no backend

esp_err_t lc3_enc_create(const lc3_enc_cfg_t *cfg, lc3_enc_t **out)
{
    (void)cfg;
    (void)out;
    return ESP_ERR_NOT_SUPPORTED;
}
size_t lc3_enc_frame_samples(const lc3_enc_t *e) { (void)e; return 0; }
esp_err_t lc3_enc_encode(lc3_enc_t *e, const int16_t *pcm, uint8_t *out, size_t out_cap,
                         size_t *out_len)
{
    (void)e; (void)pcm; (void)out; (void)out_cap; (void)out_len;
    return ESP_ERR_NOT_SUPPORTED;
}
void lc3_enc_destroy(lc3_enc_t *e) { (void)e; }

#endif
