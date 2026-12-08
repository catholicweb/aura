#include "audio_in.h"
#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "mic_i2s.h"
#include "src_tone.h"

static const char *TAG = "audio_in";

static audio_source_t *s_src[AUDIO_IN_MAX_SOURCES];
static int s_count;

esp_err_t audio_source_init(audio_source_t *src, const char *name, uint32_t sample_rate,
                            uint32_t ring_ms, const audio_source_ops_t *ops, void *ctx)
{
    if (!src || !sample_rate || !ring_ms) return ESP_ERR_INVALID_ARG;
    memset(src, 0, sizeof(*src));
    src->name = name;
    src->sample_rate = sample_rate;
    src->ops = ops;
    src->ctx = ctx;
    src->default_ring_ms = ring_ms;
    return ESP_OK;
}

bool audio_source_push(audio_source_t *src, const int16_t *s, size_t n)
{
    int pk = 0;
    for (size_t i = 0; i < n; i++) {
        int v = s[i] < 0 ? -(int)s[i] : s[i];
        if (v > pk) pk = v;
    }
    if (pk > 32767) pk = 32767;
    if (pk > src->peak) src->peak = (int16_t)pk;
    src->samples_in += n;
    bool ok = true;
    int nr = src->n_readers;
    for (int i = 0; i < nr; i++) {
        if (xRingbufferSend(src->readers[i], s, n * sizeof(int16_t), 0) != pdTRUE) {
            src->overruns++;
            ok = false;
        }
    }
    return ok;
}

int audio_source_add_reader(audio_source_t *src, uint32_t ring_ms)
{
    if (!src || src->n_readers >= AUDIO_IN_MAX_READERS) return -1;
    if (!ring_ms) ring_ms = src->default_ring_ms;
    size_t bytes = (size_t)(src->sample_rate / 1000) * ring_ms * sizeof(int16_t);
    RingbufHandle_t rb = xRingbufferCreate(bytes, RINGBUF_TYPE_BYTEBUF);
    if (!rb) return -1;
    int idx = src->n_readers;
    src->readers[idx] = rb;
    src->reader_bytes[idx] = bytes;
    src->n_readers = idx + 1;   // publish last: the capture task iterates n_readers
    return idx;
}

size_t audio_source_read(audio_source_t *src, int reader, int16_t *dst, size_t max_samples,
                         uint32_t timeout_ms)
{
    if (reader < 0 || reader >= src->n_readers) return 0;
    size_t got = 0;
    void *p = xRingbufferReceiveUpTo(src->readers[reader], &got, pdMS_TO_TICKS(timeout_ms),
                                     max_samples * sizeof(int16_t));
    if (!p) return 0;
    memcpy(dst, p, got);
    vRingbufferReturnItem(src->readers[reader], p);
    return got / sizeof(int16_t);
}

void audio_source_get_stats(audio_source_t *src, audio_stats_t *out)
{
    size_t used_b = 0;
    for (int i = 0; i < src->n_readers; i++) {
        size_t free_b = xRingbufferGetCurFreeSize(src->readers[i]);
        size_t u = free_b < src->reader_bytes[i] ? src->reader_bytes[i] - free_b : 0;
        if (u > used_b) used_b = u;
    }
    out->peak = src->peak;
    src->peak = 0;
    out->overruns = src->overruns;
    out->samples_in = src->samples_in;
    out->ring_fill_samples = used_b / sizeof(int16_t);
    out->capture_latency_us = src->capture_latency_us;
}

esp_err_t audio_in_register(audio_source_t *src)
{
    if (!src) return ESP_ERR_INVALID_ARG;
    if (s_count >= AUDIO_IN_MAX_SOURCES) return ESP_ERR_NO_MEM;
    s_src[s_count++] = src;
    return ESP_OK;
}

int audio_in_count(void) { return s_count; }

audio_source_t *audio_in_get(int idx)
{
    return (idx >= 0 && idx < s_count) ? s_src[idx] : NULL;
}

#if CONFIG_AB_AUDIO_LEVEL_LOG
static void monitor_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        for (int i = 0; i < s_count; i++) {
            audio_stats_t st;
            audio_source_get_stats(s_src[i], &st);
            int db10 = st.peak ? (int)lroundf(200.0f * log10f(st.peak / 32768.0f)) : -960;
            int a = db10 < 0 ? -db10 : db10;
            uint32_t fill_ms = st.ring_fill_samples / (s_src[i]->sample_rate / 1000);
            ESP_LOGI(TAG, "%s: peak %s%d.%d dBFS, ring %u ms, overruns %u, cap latency ~%u ms",
                     s_src[i]->name, db10 < 0 ? "-" : "", a / 10, a % 10, (unsigned)fill_ms,
                     (unsigned)st.overruns, (unsigned)(st.capture_latency_us / 1000));
        }
    }
}
#endif

esp_err_t audio_in_start(void)
{
    const uint32_t rate = CONFIG_AB_AUDIO_SAMPLE_RATE;
    const uint32_t frame_ms = CONFIG_AB_AUDIO_FRAME_MS;
    const uint32_t ring_ms = CONFIG_AB_AUDIO_RING_MS;
    audio_source_t *src = NULL;

#if CONFIG_AB_AUDIO_TONE_ONLY
    ESP_LOGW(TAG, "TONE ONLY (CONFIG_AB_AUDIO_TONE_ONLY=y): microphone not started, every BIG sends "
                  "a 440 Hz tone");
#endif

#if CONFIG_AB_MIC_ENABLED && !CONFIG_AB_AUDIO_TONE_ONLY
    mic_i2s_cfg_t mc = {
        .pin_clk = CONFIG_AB_MIC_PIN_CLK,
        .pin_ws = CONFIG_AB_MIC_PIN_WS,
        .pin_din = CONFIG_AB_MIC_PIN_DIN,
#if CONFIG_AB_MIC_TYPE_PDM
        .pdm = true,
#else
        .pdm = false,
#endif
        .right_channel = CONFIG_AB_MIC_RIGHT_CHANNEL,
        .pin_mclk = CONFIG_AB_MIC_PIN_MCLK,
        .i2c_sda = CONFIG_AB_MIC_CODEC_I2C_SDA,
        .i2c_scl = CONFIG_AB_MIC_CODEC_I2C_SCL,
        .codec_addr = CONFIG_AB_MIC_CODEC_I2C_ADDR,
        .gain_db = CONFIG_AB_MIC_CODEC_GAIN_DB,
#if CONFIG_AB_MIC_TYPE_ES8311
        .es8311 = true,
#else
        .es8311 = false,
#endif
        .rshift = CONFIG_AB_MIC_I2S_RSHIFT,
        .sample_rate = rate,
        .frame_ms = frame_ms,
        .ring_ms = ring_ms,
    };
    esp_err_t e = mic_i2s_create(&mc, &src);
    if (e == ESP_OK) {
        audio_in_register(src);
    } else {
        ESP_LOGW(TAG, "on-board mic not available: %s", esp_err_to_name(e));
    }
#endif

#if CONFIG_AB_AUDIO_TEST_TONE || CONFIG_AB_AUDIO_TONE_ONLY
    if (src_tone_create(rate, frame_ms, ring_ms, &src) == ESP_OK) {
        audio_in_register(src);
    }
#endif

    for (int i = 0; i < s_count;) {
        esp_err_t e2 = s_src[i]->ops->start(s_src[i]);
        ESP_LOGI(TAG, "source '%s' @ %u Hz: %s", s_src[i]->name, (unsigned)s_src[i]->sample_rate,
                 esp_err_to_name(e2));
        if (e2 != ESP_OK) {
            // A source that did not start never delivers audio: the BIG would sit on it forever,
            // advertise a stream and send nothing. Drop it so the others (or the fallback) are used.
            ESP_LOGE(TAG, "source '%s' failed to start, not used", s_src[i]->name);
            s_src[i] = s_src[--s_count];
            s_src[s_count] = NULL;
            continue;
        }
        i++;
    }
#if CONFIG_AB_AUDIO_TONE_FALLBACK
    if (s_count == 0) {
        ESP_LOGE(TAG, "no working audio source: falling back to the 440 Hz test tone so the "
                      "broadcast still goes on air");
        if (src_tone_create(rate, frame_ms, ring_ms, &src) == ESP_OK && audio_in_register(src) == ESP_OK &&
            src->ops->start(src) != ESP_OK) {
            s_src[--s_count] = NULL;
        }
    }
#endif
    if (s_count == 0) {
        ESP_LOGW(TAG, "no audio sources (set mic pins in Kconfig or enable the test tone)");
        return ESP_ERR_NOT_FOUND;
    }
#if CONFIG_AB_AUDIO_LEVEL_LOG
    xTaskCreate(monitor_task, "audio_mon", 3072, NULL, 3, NULL);
#endif
    return ESP_OK;
}
