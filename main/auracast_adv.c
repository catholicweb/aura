#include "auracast_adv.h"
#include <string.h>

typedef struct {
    uint8_t *p;
    size_t cap, n;
    bool err;
} buf_t;

static void put(buf_t *b, const void *v, size_t len)
{
    if (b->err || b->n + len > b->cap) {
        b->err = true;
        return;
    }
    memcpy(b->p + b->n, v, len);
    b->n += len;
}

static void put8(buf_t *b, uint8_t v) { put(b, &v, 1); }

// One AD structure: length, type, value.
static void put_ad(buf_t *b, uint8_t type, const void *v, size_t len)
{
    if (len + 1 > 255) {
        b->err = true;
        return;
    }
    put8(b, (uint8_t)(len + 1));
    put8(b, type);
    put(b, v, len);
}

size_t auracast_build_ext_adv(const big_profile_t *p, uint32_t id, const auracast_adv_cfg_t *cfg,
                              uint8_t *out, size_t cap)
{
    buf_t b = { out, cap, 0, false };
    uint8_t v[48];

    // Broadcast Audio Announcement: service data 0x1852 + Broadcast_ID (3 bytes, LE)
    v[0] = 0x52; v[1] = 0x18;
    v[2] = (uint8_t)id; v[3] = (uint8_t)(id >> 8); v[4] = (uint8_t)(id >> 16);
    put_ad(&b, 0x16, v, 5);

    // Public Broadcast Announcement: service data 0x1856, features, metadata length 0.
    // features: bit0 encrypted, bit1 standard quality (16/24 kHz), bit2 high quality (48 kHz)
    if (!(cfg && cfg->omit_pba)) {
        v[0] = 0x56; v[1] = 0x18;
        v[2] = (uint8_t)((p->encrypted ? 0x01 : 0x00) | (p->sample_rate >= 48000 ? 0x04 : 0x02));
        v[3] = 0x00;
        put_ad(&b, 0x16, v, 4);
    }

    // Broadcast Name (AD type 0x30)
    put_ad(&b, 0x30, p->name, strnlen(p->name, sizeof(p->name)));

    // Complete Local Name (AD type 0x09): the Flip 7 sends it right after the Broadcast Name
    if (cfg && cfg->device_name) put_ad(&b, 0x09, p->name, strnlen(p->name, sizeof(p->name)));

    if (cfg && cfg->appearance) {
        v[0] = 0x85; v[1] = 0x08;   // 0x0885 Broadcasting Device
        put_ad(&b, 0x19, v, 2);
    }
    if (cfg && cfg->jbl_compat) {
        if (cfg->mfg && cfg->mfg_len >= 2) {
            put_ad(&b, 0xFF, cfg->mfg, cfg->mfg_len);   // copied from a real source
        } else {
            if (cfg->zero_bytes > 32) return 0;
            size_t n = 0;
            v[n++] = (uint8_t)cfg->company_id;
            v[n++] = (uint8_t)(cfg->company_id >> 8);
            memset(&v[n], 0, cfg->zero_bytes);
            n += cfg->zero_bytes;
            v[n++] = (uint8_t)(cfg->tail >> 8);
            v[n++] = (uint8_t)cfg->tail;
            put_ad(&b, 0xFF, v, n);
        }
    }
    if (cfg && cfg->extra && cfg->extra_len) {
        // Must be a clean sequence of AD structures, otherwise the whole payload would be garbage.
        size_t i = 0;
        while (i < cfg->extra_len) {
            size_t l = cfg->extra[i];
            if (l == 0 || i + 1 + l > cfg->extra_len) return 0;
            i += 1 + l;
        }
        put(&b, cfg->extra, cfg->extra_len);
    }
    return b.err ? 0 : b.n;
}

static uint8_t fs_code(uint32_t hz)
{
    switch (hz) {
    case 8000: return 0x01;
    case 11025: return 0x02;
    case 16000: return 0x03;
    case 22050: return 0x04;
    case 24000: return 0x05;
    case 32000: return 0x06;
    case 44100: return 0x07;
    case 48000: return 0x08;
    default: return 0;
    }
}

size_t auracast_build_base(const big_profile_t *p, uint8_t *out, size_t cap, uint16_t context)
{
    uint8_t fs = fs_code(p->sample_rate);
    if (!fs || (p->frame_us != 7500 && p->frame_us != 10000)) return 0;
    uint8_t fd = p->frame_us == 7500 ? 0x00 : 0x01;

    buf_t b = { out, cap, 0, false };
    put8(&b, 0);                       // AD length, patched at the end
    put8(&b, 0x16);                    // service data
    put8(&b, 0x51); put8(&b, 0x18);    // Basic Audio Announcement 0x1851

    put8(&b, (uint8_t)p->presentation_delay_us);
    put8(&b, (uint8_t)(p->presentation_delay_us >> 8));
    put8(&b, (uint8_t)(p->presentation_delay_us >> 16));
    put8(&b, 1);                       // one subgroup
    put8(&b, 1);                       // one BIS (mono)

    const uint8_t codec_id[5] = { 0x06, 0x00, 0x00, 0x00, 0x00 };   // LC3
    put(&b, codec_id, sizeof(codec_id));

    // Codec_Specific_Configuration (LTV): sampling freq, frame duration, octets per frame
    const uint8_t cfgv[] = { 2, 0x01, fs, 2, 0x02, fd, 3, 0x04,
                             (uint8_t)p->octets_per_frame, (uint8_t)(p->octets_per_frame >> 8),
                             2, 0x05, 1 };   // codec frame blocks per SDU = 1 (the Flip 7 sends it)
    put8(&b, sizeof(cfgv));
    put(&b, cfgv, sizeof(cfgv));

    // Metadata (LTV): Streaming_Audio_Contexts = `context`, Language, Program_Info = name
    uint8_t meta[64];
    size_t m = 0;
    meta[m++] = 3; meta[m++] = 0x02; meta[m++] = (uint8_t)context; meta[m++] = (uint8_t)(context >> 8);
    meta[m++] = 4; meta[m++] = 0x04; memcpy(&meta[m], p->language, 3); m += 3;
    size_t nl = strnlen(p->name, sizeof(p->name));
    meta[m++] = (uint8_t)(nl + 1); meta[m++] = 0x03; memcpy(&meta[m], p->name, nl); m += nl;
    put8(&b, (uint8_t)m);
    put(&b, meta, m);

    put8(&b, 1);                       // BIS index 1
    put8(&b, 0);                       // no BIS-specific codec config

    if (b.err || b.n - 1 > 255) return 0;
    out[0] = (uint8_t)(b.n - 1);
    return b.n;
}

uint32_t auracast_broadcast_id(const uint8_t mac[6], uint8_t big_index)
{
    uint32_t h = 2166136261u;   // FNV-1a
    for (int i = 0; i < 6; i++) { h ^= mac[i]; h *= 16777619u; }
    h ^= big_index; h *= 16777619u;
    h &= 0xFFFFFF;
    return h ? h : 1;
}
