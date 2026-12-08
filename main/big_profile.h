#pragma once
// Parameters of one Broadcast Isochronous Group (BIG) with a single BIS (mono), plus presets,
// validation and NVS storage.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define BIG_MAX 4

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
    bool jbl_compat;               // add the Harman manufacturer data JBL receivers look for
    uint32_t broadcast_id;         // 24-bit Broadcast_ID, 0 = derive from the Bluetooth MAC
} big_profile_t;

typedef enum {
    BIG_PRESET_LOW_LATENCY,   // 2M PHY, 10 ms frames, few retransmissions
    BIG_PRESET_LONG_RANGE,    // 1M PHY, 10 ms frames, more retransmissions, more TX power
    BIG_PRESET_INTEROP,       // standard BAP 48_2_2 (1M PHY, 10 ms, 100 B, RTN 4, 65 ms, PD 80 ms like the Flip 7)
} big_preset_t;

// Values follow the shape of the BAP QoS sets; they must be validated on the real hardware.
void big_profile_preset(big_preset_t preset, const char *name, const char *lang,
                        big_profile_t *out);
// false + message in err if the profile is not usable.
bool big_profile_validate(const big_profile_t *p, char *err, size_t cap);
uint32_t big_profile_bitrate_bps(const big_profile_t *p);

// NVS storage (namespace "aura"). ESP_ERR_NOT_FOUND if nothing saved,
// ESP_ERR_INVALID_VERSION if the stored layout is from another firmware.
esp_err_t big_store_load(big_profile_t *list, size_t max, size_t *count);
esp_err_t big_store_save(const big_profile_t *list, size_t count);

// Loads profiles from NVS (or builds defaults from Kconfig) and starts one BIG per profile.
esp_err_t big_manager_start(void);

// Copy of the profiles big_manager_start() is running (saved ones, or the Kconfig defaults).
// Returns how many were copied; 0 before big_manager_start() ran.
size_t big_manager_active(big_profile_t *out, size_t max);
