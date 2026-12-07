#include "auracast_parse.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LINE_MAX_LEN 256
#define HEX_MAX_BYTES 64

int auracast_hex_decode(const char *hex, uint8_t *out, size_t cap)
{
    if (!hex) return 0;
    size_t n = 0;
    int hi = -1;
    for (const char *p = hex; *p; p++) {
        char c = *p;
        if (c == ' ' || c == ':' || c == '-' || c == ',' || c == '\t') continue;
        if (c == '0' && (p[1] == 'x' || p[1] == 'X') && hi < 0) {   // "0x" prefix between bytes
            p++;
            continue;
        }
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return -1;
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= cap) return -1;
            out[n++] = (uint8_t)((hi << 4) | v);
            hi = -1;
        }
    }
    return hi >= 0 ? -1 : (int)n;
}

size_t auracast_hex_encode(const uint8_t *d, size_t n, char *out, size_t cap)
{
    if (!cap) return 0;
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        size_t need = (i ? 3 : 2);
        if (w + need + 1 > cap) {
            if (cap >= 4 && w + 4 <= cap) {
                memcpy(out + w, "...", 3);
                w += 3;
            }
            break;
        }
        w += (size_t)snprintf(out + w, cap - w, i ? " %02X" : "%02X", d[i]);
    }
    out[w] = 0;
    return w;
}

bool auracast_ad_find(const uint8_t *d, size_t n, uint8_t type, const uint8_t **val, size_t *len)
{
    size_t i = 0;
    while (i + 1 < n) {
        size_t l = d[i];
        if (l == 0 || i + 1 + l > n) return false;
        if (d[i + 1] == type) {
            *val = &d[i + 2];
            *len = l - 1;
            return true;
        }
        i += 1 + l;
    }
    return false;
}

bool auracast_ad_find_service16(const uint8_t *d, size_t n, uint16_t uuid, const uint8_t **val,
                                size_t *len)
{
    size_t i = 0;
    while (i + 1 < n) {
        size_t l = d[i];
        if (l == 0 || i + 1 + l > n) return false;
        if (d[i + 1] == 0x16 && l >= 3 && (uint16_t)(d[i + 2] | (d[i + 3] << 8)) == uuid) {
            *val = &d[i + 4];
            *len = l - 3;
            return true;
        }
        i += 1 + l;
    }
    return false;
}

bool auracast_find_broadcast_id(const uint8_t *d, size_t n, uint32_t *id)
{
    const uint8_t *v;
    size_t l;
    if (!auracast_ad_find_service16(d, n, 0x1852, &v, &l) || l < 3) return false;
    *id = (uint32_t)v[0] | ((uint32_t)v[1] << 8) | ((uint32_t)v[2] << 16);
    return true;
}

// ---- formatting helpers -------------------------------------------------------------
static void emitf(auracast_emit_fn emit, void *ctx, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void emitf(auracast_emit_fn emit, void *ctx, const char *fmt, ...)
{
    char line[LINE_MAX_LEN];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    emit(ctx, line);
}

static void hexs(const uint8_t *d, size_t n, char *out, size_t cap)
{
    if (n > HEX_MAX_BYTES) {
        auracast_hex_encode(d, HEX_MAX_BYTES, out, cap);
        size_t l = strlen(out);
        if (l + 5 < cap) strcpy(out + l, " ...");
    } else {
        auracast_hex_encode(d, n, out, cap);
    }
}

static void text(const uint8_t *d, size_t n, char *out, size_t cap)
{
    size_t w = 0;
    for (size_t i = 0; i < n && w + 1 < cap; i++) out[w++] = isprint(d[i]) ? (char)d[i] : '?';
    out[w] = 0;
}

static uint32_t le(const uint8_t *p, size_t n)
{
    uint32_t v = 0;
    for (size_t i = 0; i < n && i < 4; i++) v |= (uint32_t)p[i] << (8 * i);
    return v;
}

static const char *freq_name(uint8_t c)
{
    static const char *t[] = { "?", "8 kHz", "11.025 kHz", "16 kHz", "22.05 kHz", "24 kHz",
                               "32 kHz", "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz",
                               "176.4 kHz", "192 kHz", "384 kHz" };
    return c < sizeof(t) / sizeof(t[0]) ? t[c] : "?";
}

// ---- LTV decoders -------------------------------------------------------------------
static void describe_codec_ltv(const uint8_t *d, size_t n, const char *indent,
                               auracast_emit_fn emit, void *ctx)
{
    char hx[3 * 16 + 8];
    size_t i = 0;
    while (i < n) {
        size_t l = d[i];
        if (l == 0 || i + 1 + l > n) {
            emitf(emit, ctx, "%smalformed codec LTV", indent);
            return;
        }
        uint8_t t = d[i + 1];
        const uint8_t *v = &d[i + 2];
        size_t vl = l - 1;
        if (t == 0x01 && vl == 1) emitf(emit, ctx, "%ssampling frequency: 0x%02X = %s", indent, v[0], freq_name(v[0]));
        else if (t == 0x02 && vl == 1) emitf(emit, ctx, "%sframe duration: %s ms", indent, v[0] == 0 ? "7.5" : v[0] == 1 ? "10" : "?");
        else if (t == 0x03 && vl == 4) emitf(emit, ctx, "%saudio channel allocation: 0x%08X%s", indent, (unsigned)le(v, 4),
                                             le(v, 4) == 1 ? " (front left)" : le(v, 4) == 2 ? " (front right)" : le(v, 4) == 3 ? " (front left + right)" : "");
        else if (t == 0x04 && vl == 2) emitf(emit, ctx, "%soctets per codec frame: %u", indent, (unsigned)le(v, 2));
        else if (t == 0x05 && vl == 1) emitf(emit, ctx, "%scodec frames per SDU: %u", indent, v[0]);
        else {
            hexs(v, vl, hx, sizeof(hx));
            emitf(emit, ctx, "%scodec LTV type 0x%02X: %s", indent, t, hx);
        }
        i += 1 + l;
    }
}

static void describe_meta_ltv(const uint8_t *d, size_t n, const char *indent,
                              auracast_emit_fn emit, void *ctx)
{
    char hx[3 * 16 + 8], tx[64];
    size_t i = 0;
    while (i < n) {
        size_t l = d[i];
        if (l == 0 || i + 1 + l > n) {
            emitf(emit, ctx, "%smalformed metadata LTV", indent);
            return;
        }
        uint8_t t = d[i + 1];
        const uint8_t *v = &d[i + 2];
        size_t vl = l - 1;
        if (t == 0x01 && vl == 2) emitf(emit, ctx, "%spreferred audio contexts: 0x%04X", indent, (unsigned)le(v, 2));
        else if (t == 0x02 && vl == 2) emitf(emit, ctx, "%sstreaming audio contexts: 0x%04X%s", indent, (unsigned)le(v, 2),
                                             le(v, 2) == 0x0004 ? " (media)" : le(v, 2) == 0x0001 ? " (unspecified)" : "");
        else if (t == 0x03) { text(v, vl, tx, sizeof(tx)); emitf(emit, ctx, "%sprogram info: \"%s\"", indent, tx); }
        else if (t == 0x04 && vl == 3) { text(v, vl, tx, sizeof(tx)); emitf(emit, ctx, "%slanguage: %s", indent, tx); }
        else if (t == 0x09 && vl == 0) emitf(emit, ctx, "%sbroadcast audio immediate rendering flag", indent);
        else {
            hexs(v, vl, hx, sizeof(hx));
            emitf(emit, ctx, "%smetadata type 0x%02X: %s", indent, t, hx);
        }
        i += 1 + l;
    }
}

// ---- extended advertising -----------------------------------------------------------
void auracast_describe_ext_adv(const uint8_t *d, size_t n, auracast_emit_fn emit, void *ctx)
{
    char hx[3 * HEX_MAX_BYTES + 8], tx[64];
    size_t i = 0;
    while (i < n) {
        size_t l = d[i];
        if (l == 0) break;
        if (i + 1 + l > n) {
            emitf(emit, ctx, "AD structure at offset %u is cut (len %u, %u left)", (unsigned)i, (unsigned)l, (unsigned)(n - i - 1));
            return;
        }
        uint8_t t = d[i + 1];
        const uint8_t *v = &d[i + 2];
        size_t vl = l - 1;
        if (t == 0x16 && vl >= 2) {
            unsigned uuid = (unsigned)le(v, 2);
            const uint8_t *sv = v + 2;
            size_t sl = vl - 2;
            if (uuid == 0x1852 && sl >= 3) {
                emitf(emit, ctx, "Broadcast Audio Announcement (0x1852): broadcast id 0x%06X", (unsigned)le(sv, 3));
            } else if (uuid == 0x1856 && sl >= 2) {
                emitf(emit, ctx, "Public Broadcast Announcement (0x1856): features 0x%02X (%s%s%s), metadata %u B",
                      sv[0], (sv[0] & 1) ? "encrypted " : "open ", (sv[0] & 2) ? "standard-quality " : "",
                      (sv[0] & 4) ? "high-quality" : "", sv[1]);
                if (sl >= 2u + sv[1] && sv[1]) describe_meta_ltv(sv + 2, sv[1], "    ", emit, ctx);
            } else {
                hexs(sv, sl, hx, sizeof(hx));
                emitf(emit, ctx, "Service data UUID 0x%04X: %s", uuid, hx);
            }
        } else if (t == 0x30) {
            text(v, vl, tx, sizeof(tx));
            emitf(emit, ctx, "Broadcast Name (0x30): \"%s\"", tx);
        } else if (t == 0xFF && vl >= 2) {
            unsigned cid = (unsigned)le(v, 2);
            hexs(v + 2, vl - 2, hx, sizeof(hx));
            emitf(emit, ctx, "Manufacturer data: company 0x%04X%s, %u payload bytes: %s", cid,
                  cid == 0x0057 ? " (Harman)" : "", (unsigned)(vl - 2), hx);
            hexs(v, vl, hx, sizeof(hx));
            emitf(emit, ctx, "    full value (company id little-endian first): %s", hx);
        } else if (t == 0x19 && vl == 2) {
            emitf(emit, ctx, "Appearance: 0x%04X%s", (unsigned)le(v, 2), le(v, 2) == 0x0885 ? " (Broadcasting Device)" : "");
        } else if (t == 0x0A && vl == 1) {
            emitf(emit, ctx, "TX power level: %d dBm", (int8_t)v[0]);
        } else if (t == 0x01 && vl == 1) {
            emitf(emit, ctx, "Flags: 0x%02X", v[0]);
        } else if (t == 0x08 || t == 0x09) {
            text(v, vl, tx, sizeof(tx));
            emitf(emit, ctx, "%s device name: \"%s\"", t == 0x08 ? "Shortened" : "Complete", tx);
        } else {
            hexs(v, vl, hx, sizeof(hx));
            emitf(emit, ctx, "AD type 0x%02X (%u B): %s", t, (unsigned)vl, hx);
        }
        i += 1 + l;
    }
}

// ---- BASE ---------------------------------------------------------------------------
bool auracast_describe_base(const uint8_t *d, size_t n, auracast_emit_fn emit, void *ctx)
{
    const uint8_t *b;
    size_t bl;
    if (!auracast_ad_find_service16(d, n, 0x1851, &b, &bl)) return false;
    if (bl < 4) {
        emitf(emit, ctx, "BASE too short (%u B)", (unsigned)bl);
        return false;
    }
    size_t p = 0;
    emitf(emit, ctx, "BASE: presentation delay %u us, %u subgroup(s)", (unsigned)le(b, 3), b[3]);
    unsigned sg_n = b[3];
    p = 4;
    for (unsigned sg = 0; sg < sg_n; sg++) {
        if (p + 1 + 5 + 1 > bl) goto cut;
        unsigned num_bis = b[p++];
        emitf(emit, ctx, "  subgroup %u: %u BIS, codec format 0x%02X (%s), company 0x%04X, vendor 0x%04X", sg, num_bis,
              b[p], b[p] == 0x06 ? "LC3" : "?", (unsigned)le(&b[p + 1], 2), (unsigned)le(&b[p + 3], 2));
        p += 5;
        size_t cl = b[p++];
        if (p + cl + 1 > bl) goto cut;
        describe_codec_ltv(&b[p], cl, "    ", emit, ctx);
        p += cl;
        size_t ml = b[p++];
        if (p + ml > bl) goto cut;
        describe_meta_ltv(&b[p], ml, "    ", emit, ctx);
        p += ml;
        for (unsigned k = 0; k < num_bis; k++) {
            if (p + 2 > bl) goto cut;
            unsigned idx = b[p++];
            size_t bcl = b[p++];
            if (p + bcl > bl) goto cut;
            emitf(emit, ctx, "    BIS index %u%s", idx, bcl ? "" : " (no BIS-specific config)");
            if (bcl) describe_codec_ltv(&b[p], bcl, "      ", emit, ctx);
            p += bcl;
        }
    }
    return true;
cut:
    emitf(emit, ctx, "BASE is cut or malformed at byte %u of %u", (unsigned)p, (unsigned)bl);
    return false;
}
