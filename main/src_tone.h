#pragma once
#include "audio_in.h"

// Software 440 Hz sine (-12 dBFS), paced in real time. Lets the rest of the
// pipeline (LC3, USB, DSP) be developed and tested without a microphone.
esp_err_t src_tone_create(uint32_t sample_rate, uint32_t frame_ms, uint32_t ring_ms,
                          audio_source_t **out);
