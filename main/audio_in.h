#pragma once
// Audio capture abstraction: every source (on-board mic, extra mics, test tone)
// pushes mono int16 PCM into its own ring buffer; consumers (LC3 encoder, USB,
// DSP...) read from it with audio_source_read().
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"

#define AUDIO_IN_MAX_SOURCES 4
#define AUDIO_IN_MAX_READERS 4   // independent consumers (e.g. one per BIG) per source

typedef struct audio_source audio_source_t;

typedef struct {
    esp_err_t (*start)(audio_source_t *src);
    void (*stop)(audio_source_t *src);
} audio_source_ops_t;

struct audio_source {
    const char *name;
    uint32_t sample_rate;
    const audio_source_ops_t *ops;
    void *ctx;
    RingbufHandle_t readers[AUDIO_IN_MAX_READERS];   // one ring per consumer
    size_t reader_bytes[AUDIO_IN_MAX_READERS];
    volatile int n_readers;
    uint32_t default_ring_ms;
    uint32_t capture_latency_us;   // estimate: chunk accumulation + one DMA frame
    volatile uint32_t overruns;    // chunks dropped because the ring was full
    volatile uint32_t samples_in;
    volatile int16_t peak;         // max |sample| since last audio_source_get_stats()
};

typedef struct {
    int16_t peak;
    uint32_t overruns;
    uint32_t samples_in;
    uint32_t ring_fill_samples;
    uint32_t capture_latency_us;
} audio_stats_t;

// --- For source drivers -----------------------------------------------------
esp_err_t audio_source_init(audio_source_t *src, const char *name, uint32_t sample_rate,
                            uint32_t ring_ms, const audio_source_ops_t *ops, void *ctx);
// Called from the driver's capture task. Never blocks; drops the chunk if the ring is full.
bool audio_source_push(audio_source_t *src, const int16_t *samples, size_t n);

// --- For consumers ----------------------------------------------------------
// Returns the number of samples copied (0 on timeout). May return fewer than asked.
// Every consumer gets its own ring (fan-out), so several BIGs/outputs can share one source.
// ring_ms = 0 uses the source's default. Returns the reader index, or <0 on error.
int audio_source_add_reader(audio_source_t *src, uint32_t ring_ms);
size_t audio_source_read(audio_source_t *src, int reader, int16_t *dst, size_t max_samples,
                         uint32_t timeout_ms);
void audio_source_get_stats(audio_source_t *src, audio_stats_t *out);

// --- Registry ---------------------------------------------------------------
esp_err_t audio_in_register(audio_source_t *src);
int audio_in_count(void);
audio_source_t *audio_in_get(int idx);

// Creates the sources enabled in Kconfig, starts them and the level monitor.
// Never fatal: main() only logs the result so OTA keeps working without audio hardware.
esp_err_t audio_in_start(void);

#ifndef CONFIG_AB_MIC_RIGHT_CHANNEL
#define CONFIG_AB_MIC_RIGHT_CHANNEL 0
#endif
