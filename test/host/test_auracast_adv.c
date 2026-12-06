#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "auracast_adv.h"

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

static void dump(const char *t, const uint8_t *d, size_t n)
{
    printf("%s (%zu):", t, n);
    for (size_t i = 0; i < n; i++) printf(" %02X", d[i]);
    printf("\n");
}

int main(void)
{
    big_profile_t p = prof();
    uint8_t buf[255];
    auracast_adv_cfg_t jbl = AURACAST_ADV_CFG_JBL_DEFAULT;

    size_t n = auracast_build_ext_adv(&p, 0x123456, &jbl, buf, sizeof(buf));
    dump("ext adv", buf, n);
    // 7 (BAA) + 6 (PBA) + 6 (name) + 4 (appearance) + 22 (manufacturer)
    assert(n == 7 + 6 + 6 + 4 + 22);
    const uint8_t baa[] = { 6, 0x16, 0x52, 0x18, 0x56, 0x34, 0x12 };
    assert(!memcmp(buf, baa, sizeof(baa)));
    assert(buf[7] == 5 && buf[8] == 0x16 && buf[9] == 0x56 && buf[10] == 0x18 && buf[11] == 0x04 && buf[12] == 0x00);
    assert(buf[13] == 5 && buf[14] == 0x30 && !memcmp(&buf[15], "Aura", 4));
    assert(buf[19] == 3 && buf[20] == 0x19 && buf[21] == 0x85 && buf[22] == 0x08);
    // Harman manufacturer data: length 21, 0xFF, company 57 00, 16 zeros, DF FD
    const uint8_t *m = &buf[23];
    assert(m[0] == 21 && m[1] == 0xFF && m[2] == 0x57 && m[3] == 0x00);
    for (int i = 0; i < 16; i++) assert(m[4 + i] == 0);
    assert(m[20] == 0xDF && m[21] == 0xFD);

    // encrypted + 24 kHz -> features 0x03
    p.encrypted = true; p.sample_rate = 24000;
    n = auracast_build_ext_adv(&p, 1, NULL, buf, sizeof(buf));
    assert(n == 7 + 6 + 6 && buf[11] == 0x03);

    // does not fit
    assert(auracast_build_ext_adv(&p, 1, &jbl, buf, 10) == 0);

    p = prof();
    n = auracast_build_base(&p, buf, sizeof(buf));
    dump("base", buf, n);
    assert(n > 0 && buf[0] == n - 1 && buf[1] == 0x16 && buf[2] == 0x51 && buf[3] == 0x18);
    assert(buf[4] == 0x40 && buf[5] == 0x9C && buf[6] == 0x00);   // 40000 us = 0x009C40
    assert(buf[7] == 1 && buf[8] == 1);
    assert(buf[9] == 0x06);                                         // LC3
    assert(buf[14] == 10 && buf[15] == 2 && buf[16] == 0x01 && buf[17] == 0x08);   // 48 kHz
    assert(buf[18] == 2 && buf[19] == 0x02 && buf[20] == 0x01);                    // 10 ms
    assert(buf[21] == 3 && buf[22] == 0x04 && buf[23] == 100 && buf[24] == 0);     // 100 octets
    p.frame_us = 7500; p.sample_rate = 44100;
    assert(auracast_build_base(&p, buf, sizeof(buf)) > 0);
    p.sample_rate = 12345;
    assert(auracast_build_base(&p, buf, sizeof(buf)) == 0);

    const uint8_t mac[6] = { 1, 2, 3, 4, 5, 6 };
    uint32_t a = auracast_broadcast_id(mac, 0), b = auracast_broadcast_id(mac, 1);
    assert(a != 0 && a <= 0xFFFFFF && a != b && a == auracast_broadcast_id(mac, 0));

    printf("OK\n");
    return 0;
}
