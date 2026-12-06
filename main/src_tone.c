#include "src_tone.h"
#include <math.h>
#include <stdlib.h>
#include "esp_log.h"
#include "freertos/task.h"

static const char *TAG = "src_tone";

#define TONE_HZ 440.0f
#define TONE_AMP 8192.0f   // -12 dBFS

typedef struct {
    audio_source_t src;
    uint32_t frame_ms;
    volatile bool run;
} tone_t;

static void tone_task(void *arg)
{
    tone_t *t = arg;
    const size_t n = (size_t)t->src.sample_rate * t->frame_ms / 1000;
    int16_t *buf = malloc(n * sizeof(int16_t));
    if (!buf) {
        ESP_LOGE(TAG, "no memory");
        vTaskDelete(NULL);
    }
    const float step = 2.0f * (float)M_PI * TONE_HZ / (float)t->src.sample_rate;
    float phase = 0.0f;
    TickType_t last = xTaskGetTickCount();
    while (t->run) {
        for (size_t i = 0; i < n; i++) {
            buf[i] = (int16_t)(TONE_AMP * sinf(phase));
            phase += step;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
        }
        audio_source_push(&t->src, buf, n);
        vTaskDelayUntil(&last, pdMS_TO_TICKS(t->frame_ms));
    }
    free(buf);
    vTaskDelete(NULL);
}

static esp_err_t tone_start(audio_source_t *s)
{
    tone_t *t = s->ctx;
    t->run = true;
    return xTaskCreatePinnedToCore(tone_task, "tone", 4096, t, 10, NULL, 0) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static void tone_stop(audio_source_t *s)
{
    ((tone_t *)s->ctx)->run = false;
}

static const audio_source_ops_t s_ops = { .start = tone_start, .stop = tone_stop };

esp_err_t src_tone_create(uint32_t sample_rate, uint32_t frame_ms, uint32_t ring_ms,
                          audio_source_t **out)
{
    tone_t *t = calloc(1, sizeof(*t));
    if (!t) return ESP_ERR_NO_MEM;
    t->frame_ms = frame_ms;
    esp_err_t e = audio_source_init(&t->src, "tone-440", sample_rate, ring_ms, &s_ops, t);
    if (e != ESP_OK) {
        free(t);
        return e;
    }
    *out = &t->src;
    return ESP_OK;
}
