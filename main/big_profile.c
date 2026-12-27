#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "big_profile.h"

void big_profile_preset(big_preset_t preset, const char *name, const char *lang,
                        big_profile_t *out)
{
    memset(out, 0, sizeof(*out));
    out->source_index = 0;
    out->sample_rate = 48000;
    out->tx_power_dbm = 127;
    out->jbl_compat = true;   // harmless for other receivers, required by JBL ones
    switch (preset) {
    case BIG_PRESET_LONG_RANGE:
        out->frame_us = 10000;
        out->octets_per_frame = 100;          // 80 kbps
        out->rtn = 4;
        out->max_transport_latency_ms = 100;
        out->presentation_delay_us = 60000;
        out->phy = BIG_PHY_1M;                // Coded PHY only if the speakers receive it
        out->tx_power_dbm = 9;                // TODO: confirm the S31 maximum
        break;
    case BIG_PRESET_INTEROP:              // BAP set 48_2_2: what every receiver must accept
        out->frame_us = 10000;
        out->octets_per_frame = 100;          // 80 kbps
        out->rtn = 4;
        out->max_transport_latency_ms = 65;
        out->presentation_delay_us = 80000;   // what the JBL Flip 7 advertises
        out->phy = BIG_PHY_1M;
        break;
    case BIG_PRESET_LOW_LATENCY:
    default:
        out->frame_us = 10000;                // 7.5 ms is not supported by every receiver
        out->octets_per_frame = 100;          // 80 kbps
        out->rtn = 2;
        out->max_transport_latency_ms = 10;   // BAP x_2_1 low-latency sets
        out->presentation_delay_us = 40000;   // every broadcast sink must support 40 ms
        out->phy = BIG_PHY_2M;
        break;
    }
    strlcpy(out->name, name ? name : "Aura", sizeof(out->name));
    strlcpy(out->language, lang ? lang : "eng", sizeof(out->language));
}

uint32_t big_profile_bitrate_bps(const big_profile_t *p)
{
    if (!p->frame_us) return 0;
    return (uint32_t)((uint64_t)p->octets_per_frame * 8u * 1000000u / p->frame_us);
}

bool big_profile_validate(const big_profile_t *p, char *err, size_t cap)
{
#define FAIL(...)                                          \
    do {                                                   \
        if (err && cap) snprintf(err, cap, __VA_ARGS__);   \
        return false;                                      \
    } while (0)

    size_t nl = strnlen(p->name, sizeof(p->name));
    if (nl < 4 || nl >= sizeof(p->name)) FAIL("name must be 4-31 characters");
    if (strnlen(p->language, sizeof(p->language)) != 3) FAIL("language must be 3 letters (ISO 639-3)");
    for (int i = 0; i < 3; i++)
        if (!islower((unsigned char)p->language[i])) FAIL("language must be lowercase letters");

    switch (p->sample_rate) {
    case 16000: case 24000: case 32000: case 48000: break;
    default: FAIL("sample rate %u not supported", (unsigned)p->sample_rate);
    }
    if (p->frame_us != 7500 && p->frame_us != 10000) FAIL("frame must be 7500 or 10000 us");
    if (p->octets_per_frame < 20 || p->octets_per_frame > 155)
        FAIL("octets per frame must be 20-155");
    if (p->rtn > 15) FAIL("rtn must be 0-15");
    if (p->max_transport_latency_ms < 5 || p->max_transport_latency_ms > 4000)
        FAIL("max transport latency must be 5-4000 ms");
    if ((uint32_t)p->max_transport_latency_ms * 1000u < p->frame_us)
        FAIL("max transport latency shorter than one frame");
    if (p->presentation_delay_us > 16000000u) FAIL("presentation delay too large");
    if (p->phy < BIG_PHY_1M || p->phy > BIG_PHY_CODED) FAIL("unknown PHY");
    if (p->tx_power_dbm != 127 && (p->tx_power_dbm < -40 || p->tx_power_dbm > 20))
        FAIL("tx power out of range");
    if (p->source_index >= 4) FAIL("source index out of range");
    if (p->encrypted) {
        size_t cl = strnlen(p->code, sizeof(p->code));
        if (cl == 0 || cl > 16) FAIL("broadcast code must be 1-16 characters");
    }
    return true;
#undef FAIL
}
