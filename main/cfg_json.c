#include "cfg_json.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------- tiny JSON reader
typedef struct {
    const char *p;
    char err[64];
} jp_t;

static bool fail(jp_t *j, const char *msg)
{
    if (!j->err[0]) snprintf(j->err, sizeof(j->err), "%s", msg);
    return false;
}

static void ws(jp_t *j)
{
    while (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n') j->p++;
}

static bool expect(jp_t *j, char c)
{
    ws(j);
    if (*j->p != c) {
        char m[24];
        snprintf(m, sizeof(m), "expected '%c'", c);
        return fail(j, m);
    }
    j->p++;
    return true;
}

static bool jp_str(jp_t *j, char *out, size_t cap)
{
    ws(j);
    if (*j->p != '"') return fail(j, "expected string");
    j->p++;
    size_t n = 0;
    while (*j->p && *j->p != '"') {
        unsigned char c = (unsigned char)*j->p++;
        if (c == '\\') {
            char e = *j->p++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case '"': case '\\': case '/': c = (unsigned char)e; break;
            case 'u': {
                unsigned v = 0;
                for (int i = 0; i < 4; i++) {
                    char h = *j->p++;
                    if (!isxdigit((unsigned char)h)) return fail(j, "bad \\u escape");
                    v = v * 16 + (unsigned)(h <= '9' ? h - '0' : (tolower(h) - 'a' + 10));
                }
                c = v < 0x80 ? (unsigned char)v : '?';   // names are ASCII; UTF-8 passes through raw
                break;
            }
            default: return fail(j, "bad escape");
            }
        }
        if (n + 1 >= cap) return fail(j, "string too long");
        out[n++] = (char)c;
    }
    if (*j->p != '"') return fail(j, "unterminated string");
    j->p++;
    out[n] = 0;
    return true;
}

static bool jp_num(jp_t *j, double *out)
{
    ws(j);
    char *e;
    double v = strtod(j->p, &e);
    if (e == j->p) return fail(j, "expected number");
    j->p = e;
    *out = v;
    return true;
}

static bool jp_bool(jp_t *j, bool *out)
{
    ws(j);
    if (!strncmp(j->p, "true", 4)) { j->p += 4; *out = true; return true; }
    if (!strncmp(j->p, "false", 5)) { j->p += 5; *out = false; return true; }
    return fail(j, "expected true/false");
}

static bool skip_value(jp_t *j, int depth)
{
    if (depth > 6) return fail(j, "nesting too deep");
    ws(j);
    char c = *j->p;
    if (c == '"') {
        j->p++;
        while (*j->p && *j->p != '"') { if (*j->p == '\\' && j->p[1]) j->p++; j->p++; }
        if (*j->p != '"') return fail(j, "unterminated string");
        j->p++;
        return true;
    }
    if (c == '{' || c == '[') {
        char close = c == '{' ? '}' : ']';
        j->p++;
        ws(j);
        if (*j->p == close) { j->p++; return true; }
        for (;;) {
            if (c == '{') {
                if (*j->p != '"') return fail(j, "expected key");
                if (!skip_value(j, depth + 1)) return false;
                if (!expect(j, ':')) return false;
            }
            if (!skip_value(j, depth + 1)) return false;
            ws(j);
            if (*j->p == ',') { j->p++; ws(j); continue; }
            return expect(j, close);
        }
    }
    if (!strncmp(j->p, "true", 4)) { j->p += 4; return true; }
    if (!strncmp(j->p, "false", 5)) { j->p += 5; return true; }
    if (!strncmp(j->p, "null", 4)) { j->p += 4; return true; }
    double d;
    return jp_num(j, &d);
}

// Next "key": of an object. 1 = key read, 0 = end of object, -1 = error.
static int obj_key(jp_t *j, char *key, size_t cap, bool *first)
{
    ws(j);
    if (*j->p == '}') { j->p++; return 0; }
    if (!*first) {
        if (*j->p != ',') { fail(j, "expected ',' or '}'"); return -1; }
        j->p++;
    }
    *first = false;
    if (!jp_str(j, key, cap) || !expect(j, ':')) return -1;
    return 1;
}

static bool jp_uint(jp_t *j, const char *key, double lo, double hi, uint32_t *out)
{
    double v;
    if (!jp_num(j, &v)) return false;
    if (v < lo || v > hi) {
        char m[64];
        snprintf(m, sizeof(m), "%s out of range", key);
        return fail(j, m);
    }
    *out = (uint32_t)v;
    return true;
}

// ---------------------------------------------------------------- parse
static bool parse_big(jp_t *j, big_profile_t *b)
{
    big_profile_preset(BIG_PRESET_INTEROP, "Aura", "eng", b);
    if (!expect(j, '{')) return false;
    bool first = true;
    char key[16];
    for (int r; (r = obj_key(j, key, sizeof(key), &first)) != 0;) {
        if (r < 0) return false;
        uint32_t u;
        double d;
        bool ok = true;
        if (!strcmp(key, "name")) ok = jp_str(j, b->name, sizeof(b->name));
        else if (!strcmp(key, "lang")) ok = jp_str(j, b->language, sizeof(b->language));
        else if (!strcmp(key, "src")) { ok = jp_uint(j, key, 0, 3, &u); b->source_index = (uint8_t)u; }
        else if (!strcmp(key, "rate")) { ok = jp_uint(j, key, 0, 192000, &u); b->sample_rate = u; }
        else if (!strcmp(key, "frame_us")) { ok = jp_uint(j, key, 0, 65535, &u); b->frame_us = (uint16_t)u; }
        else if (!strcmp(key, "octets")) { ok = jp_uint(j, key, 0, 65535, &u); b->octets_per_frame = (uint16_t)u; }
        else if (!strcmp(key, "rtn")) { ok = jp_uint(j, key, 0, 255, &u); b->rtn = (uint8_t)u; }
        else if (!strcmp(key, "lat_ms")) { ok = jp_uint(j, key, 0, 65535, &u); b->max_transport_latency_ms = (uint16_t)u; }
        else if (!strcmp(key, "pd_us")) { ok = jp_uint(j, key, 0, 16000000, &u); b->presentation_delay_us = u; }
        else if (!strcmp(key, "phy")) { ok = jp_uint(j, key, 0, 255, &u); b->phy = (big_phy_t)u; }
        else if (!strcmp(key, "tx_dbm")) {
            ok = jp_num(j, &d);
            if (ok && (d < -128 || d > 127)) ok = fail(j, "tx_dbm out of range");
            if (ok) b->tx_power_dbm = (int8_t)d;
        }
        else if (!strcmp(key, "enc")) ok = jp_bool(j, &b->encrypted);
        else if (!strcmp(key, "code")) ok = jp_str(j, b->code, sizeof(b->code));
        else if (!strcmp(key, "jbl")) ok = jp_bool(j, &b->jbl_compat);
        else if (!strcmp(key, "bid")) { ok = jp_uint(j, key, 0, 0xFFFFFF, &u); b->broadcast_id = u; }
        else ok = skip_value(j, 0);
        if (!ok) return false;
    }
    return true;
}

static bool parse_sys(jp_t *j, cfg_sys_t *s)
{
    if (!expect(j, '{')) return false;
    bool first = true;
    char key[16];
    for (int r; (r = obj_key(j, key, sizeof(key), &first)) != 0;) {
        if (r < 0) return false;
        bool ok;
        if (!strcmp(key, "name")) ok = jp_str(j, s->name, sizeof(s->name));
        else if (!strcmp(key, "usb")) ok = jp_bool(j, &s->usb);
        else if (!strcmp(key, "auracast")) ok = jp_bool(j, &s->auracast);
        else ok = skip_value(j, 0);
        if (!ok) return false;
    }
    return true;
}

void cfg_defaults(cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->sys.name, sizeof(cfg->sys.name), "aura");
    cfg->sys.usb = true;
    cfg->sys.auracast = true;
    big_profile_preset(BIG_PRESET_INTEROP, "Aura", "eng", &cfg->bigs[0]);
    cfg->n_bigs = 1;
}

bool cfg_parse(const char *json, cfg_t *cfg, char *err, size_t cap)
{
    jp_t j = { .p = json };
    cfg_t tmp = *cfg;
    bool ok = expect(&j, '{');
    bool first = true;
    char key[16];
    while (ok) {
        int r = obj_key(&j, key, sizeof(key), &first);
        if (r < 0) { ok = false; break; }
        if (r == 0) break;
        if (!strcmp(key, "sys")) {
            ok = parse_sys(&j, &tmp.sys);
        } else if (!strcmp(key, "bigs")) {
            ok = expect(&j, '[');
            size_t n = 0;
            ws(&j);
            if (ok && *j.p == ']') {
                j.p++;
            } else {
                while (ok) {
                    if (n >= BIG_MAX) { ok = fail(&j, "too many BIGs"); break; }
                    ok = parse_big(&j, &tmp.bigs[n++]);
                    if (!ok) break;
                    ws(&j);
                    if (*j.p == ',') { j.p++; continue; }
                    ok = expect(&j, ']');
                    break;
                }
            }
            if (ok) tmp.n_bigs = n;
        } else {
            ok = skip_value(&j, 0);   // "v" and anything newer
        }
    }
    if (ok) {
        ws(&j);
        if (*j.p) ok = fail(&j, "trailing data");
    }
    if (!ok) {
        if (err && cap) snprintf(err, cap, "json: %s", j.err[0] ? j.err : "invalid");
        return false;
    }
    *cfg = tmp;
    return true;
}

bool cfg_parse_secrets(const char *json, cfg_secrets_t *s, char *err, size_t cap)
{
    jp_t j = { .p = json };
    cfg_secrets_t t = { 0 };
    bool ok = expect(&j, '{');
    bool first = true;
    char key[16];
    while (ok) {
        int r = obj_key(&j, key, sizeof(key), &first);
        if (r < 0) { ok = false; break; }
        if (r == 0) break;
        if (!strcmp(key, "wifi_ssid")) { ok = jp_str(&j, t.wifi_ssid, sizeof(t.wifi_ssid)); t.has_ssid = ok; }
        else if (!strcmp(key, "wifi_pass")) { ok = jp_str(&j, t.wifi_pass, sizeof(t.wifi_pass)); t.has_pass = ok; }
        else ok = skip_value(&j, 0);
    }
    if (ok && t.has_ssid && (!t.wifi_ssid[0])) ok = fail(&j, "empty ssid");
    if (ok && t.has_pass && t.wifi_pass[0] && strlen(t.wifi_pass) < 8) ok = fail(&j, "wifi password must be 8+ characters");
    if (ok && !t.has_ssid && !t.has_pass) ok = fail(&j, "nothing to set");
    if (!ok) {
        if (err && cap) snprintf(err, cap, "secrets: %s", j.err[0] ? j.err : "invalid");
        memset(&t, 0, sizeof(t));
        return false;
    }
    *s = t;
    memset(&t, 0, sizeof(t));
    return true;
}

// ---------------------------------------------------------------- validate
bool cfg_validate(const cfg_t *cfg, int max_bigs, char *err, size_t cap)
{
#define FAIL(...)                                          \
    do {                                                   \
        if (err && cap) snprintf(err, cap, __VA_ARGS__);   \
        return false;                                      \
    } while (0)
    size_t nl = strnlen(cfg->sys.name, sizeof(cfg->sys.name));
    if (nl < 1 || nl >= sizeof(cfg->sys.name)) FAIL("device name must be 1-20 characters");
    for (size_t i = 0; i < nl; i++)
        if ((unsigned char)cfg->sys.name[i] < 0x20) FAIL("device name has control characters");
    if (cfg->n_bigs > BIG_MAX) FAIL("too many BIGs");
    if (cfg->sys.auracast && cfg->n_bigs == 0) FAIL("Auracast on needs at least one BIG");
    if (max_bigs > 0 && (int)cfg->n_bigs > max_bigs) FAIL("this build supports %d BIG(s)", max_bigs);
    for (size_t i = 0; i < cfg->n_bigs; i++) {
        char m[48];
        if (!big_profile_validate(&cfg->bigs[i], m, sizeof(m))) FAIL("BIG %u: %s", (unsigned)(i + 1), m);
    }
    return true;
#undef FAIL
}

// ---------------------------------------------------------------- serialize
typedef struct {
    char *b;
    size_t cap, n;
    bool ovf;
} wr_t;

static void wf(wr_t *w, const char *fmt, ...)
{
    if (w->ovf) return;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(w->b + w->n, w->cap - w->n, fmt, ap);
    va_end(ap);
    if (r < 0 || (size_t)r >= w->cap - w->n) w->ovf = true;
    else w->n += (size_t)r;
}

static void wstr(wr_t *w, const char *s)
{
    wf(w, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') wf(w, "\\%c", c);
        else if (c < 0x20) wf(w, "\\u%04x", c);
        else wf(w, "%c", c);
    }
    wf(w, "\"");
}

size_t cfg_serialize(const cfg_t *cfg, char *out, size_t cap)
{
    wr_t w = { out, cap, 0, false };
    if (!cap) return 0;
    wf(&w, "{\"v\":%d,\"sys\":{\"name\":", CFG_SCHEMA_VERSION);
    wstr(&w, cfg->sys.name);
    wf(&w, ",\"usb\":%s,\"auracast\":%s},\"bigs\":[", cfg->sys.usb ? "true" : "false",
       cfg->sys.auracast ? "true" : "false");
    for (size_t i = 0; i < cfg->n_bigs; i++) {
        const big_profile_t *b = &cfg->bigs[i];
        wf(&w, "%s{\"name\":", i ? "," : "");
        wstr(&w, b->name);
        wf(&w, ",\"lang\":");
        wstr(&w, b->language);
        wf(&w, ",\"src\":%u,\"rate\":%u,\"frame_us\":%u,\"octets\":%u,\"rtn\":%u,\"lat_ms\":%u,"
               "\"pd_us\":%u,\"phy\":%d,\"tx_dbm\":%d,\"enc\":%s,\"code\":",
           b->source_index, (unsigned)b->sample_rate, b->frame_us, b->octets_per_frame, b->rtn,
           b->max_transport_latency_ms, (unsigned)b->presentation_delay_us, (int)b->phy,
           (int)b->tx_power_dbm, b->encrypted ? "true" : "false");
        wstr(&w, b->code);
        wf(&w, ",\"jbl\":%s,\"bid\":%u}", b->jbl_compat ? "true" : "false", (unsigned)b->broadcast_id);
    }
    wf(&w, "]}");
    return w.ovf ? 0 : w.n;
}
