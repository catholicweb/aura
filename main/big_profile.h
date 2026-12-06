#pragma once
// Parameters of one Broadcast Isochronous Group (BIG) with a single BIS (mono).
// Presets, validation and NVS storage live in big_profile.c / big_store.c (phase 4).
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BIG_PHY_1M = 1,
    BIG_PHY_2M = 2,
    BIG_PHY_CODED = 3,
} big_phy_t;

typedef struct {
    char name[32];                 // broadcast name shown by the speaker
    char language[4];              // ISO 639-3, e.g. "eng", "spa"
    uint8_t source_index;          // which audio_in source feeds this BIG
    uint32_t sample_rate;          // Hz: 16000 / 24000 / 32000 / 48000
    uint16_t frame_us;             // LC3 frame duration: 7500 or 10000
    uint16_t octets_per_frame;     // LC3 bytes per frame (bitrate = octets*8/frame)
    uint8_t rtn;                   // retransmissions
    uint16_t max_transport_latency_ms;
    uint32_t presentation_delay_us;
    big_phy_t phy;
    int8_t tx_power_dbm;           // 127 = controller default
    bool encrypted;
    char code[17];                 // broadcast code (<= 16 chars), only if encrypted
} big_profile_t;
