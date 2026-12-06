// LC3 encoder wrapper. Backends:
//  - none:   returns ESP_ERR_NOT_SUPPORTED (default until we know what the S31 stack offers)
//  - liblc3: Google/Android liblc3 (Apache-2.0). Needs a component that provides "lc3.h"
//            (add it via main/idf_component.yml or components/liblc3) — NOT added yet.
#include "lc3_enc.h"
#include <stdlib.h>
#include "sdkconfig.h"

#if CONFIG_AB_LC3_LIBLC3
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
