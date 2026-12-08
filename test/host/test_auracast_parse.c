#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "auracast_adv.h"
#include "auracast_parse.h"

static char g_out[8192];

static void emit(void *ctx, const char *line)
{
    (void)ctx;
    strncat(g_out, line, sizeof(g_out) - strlen(g_out) - 2);
    strcat(g_out, "\n");
}

static big_profile_t prof(void)
{
    big_profile_t p;
    memset(&p, 0, sizeof(p));
    strcpy(p.name, "Aura");
    strcpy(p.language, "spa");
    p.sample_rate = 48000; p.frame_us = 10000; p.octets_per_frame = 100;
    p.presentation_delay_us = 40000;
    return p;
}

int main(void)
{
    uint8_t b[64];
    char s[128];

    // hex decode / encode
    assert(auracast_hex_decode("57 00 aB:cd-ef", b, sizeof(b)) == 5 && b[0] == 0x57 && b[2] == 0xAB && b[4] == 0xEF);
    assert(auracast_hex_decode("0x57,0x00", b, sizeof(b)) == 2 && b[0] == 0x57);
    assert(auracast_hex_decode("", b, sizeof(b)) == 0);
    assert(auracast_hex_decode("5", b, sizeof(b)) == -1);       // odd digits
    assert(auracast_hex_decode("zz", b, sizeof(b)) == -1);      // bad character
    assert(auracast_hex_decode("0102030405", b, 4) == -1);      // overflow
    const uint8_t raw[] = { 0x57, 0x00, 0xDF, 0xFD };
    assert(auracast_hex_encode(raw, sizeof(raw), s, sizeof(s)) == 11 && !strcmp(s, "57 00 DF FD"));
    auracast_hex_encode(raw, sizeof(raw), s, 8);                // truncated, still terminated
    assert(strlen(s) < 8);

    // ext adv produced by our own builder, described back
    big_profile_t p = prof();
    uint8_t adv[255];
    auracast_adv_cfg_t jbl = AURACAST_ADV_CFG_JBL_DEFAULT;
    size_t n = auracast_build_ext_adv(&p, 0x123456, &jbl, adv, sizeof(adv));
    assert(n > 0);
    uint32_t id = 0;
    assert(auracast_find_broadcast_id(adv, n, &id) && id == 0x123456);
    g_out[0] = 0;
    auracast_describe_ext_adv(adv, n, emit, NULL);
    puts(g_out);
    assert(strstr(g_out, "broadcast id 0x123456"));
    assert(strstr(g_out, "Public Broadcast Announcement"));
    assert(strstr(g_out, "high-quality"));
    assert(strstr(g_out, "\"Aura\""));
    assert(strstr(g_out, "company 0x0057 (Harman)"));
    assert(strstr(g_out, "full value (company id little-endian first): 57 00 00"));
    assert(strstr(g_out, "DF FD"));
    assert(strstr(g_out, "Broadcasting Device"));
    assert(!auracast_find_broadcast_id(adv, 5, &id));           // cut data

    // BASE produced by our own builder, described back
    uint8_t base[128];
    size_t bn = auracast_build_base(&p, base, sizeof(base), 0x0004);
    assert(bn > 0);
    g_out[0] = 0;
    assert(auracast_describe_base(base, bn, emit, NULL));
    puts(g_out);
    assert(strstr(g_out, "presentation delay 40000 us, 1 subgroup(s)"));
    assert(strstr(g_out, "LC3"));
    assert(strstr(g_out, "48 kHz"));
    assert(strstr(g_out, "frame duration: 10 ms"));
    assert(strstr(g_out, "octets per codec frame: 100"));
    assert(strstr(g_out, "streaming audio contexts: 0x0004 (media)"));
    assert(strstr(g_out, "language: spa"));
    assert(strstr(g_out, "program info: \"Aura\""));
    assert(strstr(g_out, "BIS index 1"));

    // garbage must not crash and must not claim a BASE
    g_out[0] = 0;
    assert(!auracast_describe_base(adv, n, emit, NULL));
    const uint8_t cut[] = { 12, 0x16, 0x51, 0x18, 0x40, 0x9C, 0x00, 1, 1, 0x06, 0, 0 };
    assert(!auracast_describe_base(cut, sizeof(cut), emit, NULL));
    auracast_describe_ext_adv(cut, 5, emit, NULL);

    printf("OK\n");
    return 0;
}
