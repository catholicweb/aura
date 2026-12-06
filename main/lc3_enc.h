#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct lc3_enc lc3_enc_t;

typedef struct {
    uint32_t sample_rate;
    uint16_t frame_us;          // 7500 or 10000
    uint16_t octets_per_frame;
} lc3_enc_cfg_t;

// ESP_ERR_NOT_SUPPORTED if no LC3 backend is selected (Kconfig AB_LC3_BACKEND).
esp_err_t lc3_enc_create(const lc3_enc_cfg_t *cfg, lc3_enc_t **out);
size_t lc3_enc_frame_samples(const lc3_enc_t *e);
// pcm: frame_samples mono int16. out must hold octets_per_frame bytes.
esp_err_t lc3_enc_encode(lc3_enc_t *e, const int16_t *pcm, uint8_t *out, size_t out_cap,
                         size_t *out_len);
void lc3_enc_destroy(lc3_enc_t *e);
