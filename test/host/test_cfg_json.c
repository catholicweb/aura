#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "cfg_json.h"

static char err[96];

int main(void)
{
    cfg_t c;
    cfg_defaults(&c);
    assert(cfg_validate(&c, 2, err, sizeof(err)));

    // round trip
    char js[1024];
    size_t n = cfg_serialize(&c, js, sizeof(js));
    assert(n > 0 && n < sizeof(js));
    cfg_t d;
    memset(&d, 0, sizeof(d));
    assert(cfg_parse(js, &d, err, sizeof(err)));
    assert(d.n_bigs == 1 && !strcmp(d.bigs[0].name, "Aura") && d.bigs[0].octets_per_frame == 100);
    assert(d.sys.usb && d.sys.auracast && !strcmp(d.sys.name, "aura"));

    // too small a buffer
    assert(cfg_serialize(&c, js, 20) == 0);

    // partial update: only sys, BIGs untouched
    assert(cfg_parse("{\"sys\":{\"usb\":false}}", &c, err, sizeof(err)));
    assert(!c.sys.usb && c.sys.auracast && c.n_bigs == 1);

    // BIG keys, unknown keys and escapes
    assert(cfg_parse("{\"v\":1,\"future\":{\"a\":[1,2,{\"b\":null}]},\"bigs\":[{\"name\":\"Sala \\\"A\\\"\","
                     "\"rtn\":2,\"phy\":2,\"x\":\"y\",\"enc\":true,\"code\":\"1234\",\"tx_dbm\":-4},"
                     "{\"name\":\"Second\",\"lang\":\"spa\"}]}", &c, err, sizeof(err)));
    assert(c.n_bigs == 2 && !strcmp(c.bigs[0].name, "Sala \"A\"") && c.bigs[0].rtn == 2);
    assert(c.bigs[0].phy == BIG_PHY_2M && c.bigs[0].encrypted && c.bigs[0].tx_power_dbm == -4);
    assert(!strcmp(c.bigs[1].language, "spa") && c.bigs[1].octets_per_frame == 100);
    assert(cfg_validate(&c, 2, err, sizeof(err)));
    assert(!cfg_validate(&c, 1, err, sizeof(err)));   // build supports one BIG only
    n = cfg_serialize(&c, js, sizeof(js));
    assert(n > 0);
    cfg_t e;
    memset(&e, 0, sizeof(e));
    assert(cfg_parse(js, &e, err, sizeof(err)) && e.n_bigs == 2 && !strcmp(e.bigs[0].name, "Sala \"A\""));

    // failures leave the target untouched
    cfg_t keep = c;
    assert(!cfg_parse("{\"bigs\":[{\"name\":\"x\",\"rtn\":999}]}", &c, err, sizeof(err)));
    assert(!memcmp(&keep, &c, sizeof(c)));
    assert(!cfg_parse("{\"sys\":", &c, err, sizeof(err)));
    assert(!cfg_parse("{} trailing", &c, err, sizeof(err)));
    assert(!cfg_parse("{\"bigs\":[{},{},{},{},{}]}", &c, err, sizeof(err)));   // > BIG_MAX
    assert(!cfg_parse("{\"bigs\":[{\"name\":\"0123456789012345678901234567890123456789\"}]}", &c, err, sizeof(err)));

    // validation
    cfg_defaults(&c);
    strcpy(c.bigs[0].name, "ab");
    assert(!cfg_validate(&c, 2, err, sizeof(err)) && strstr(err, "BIG 1"));
    cfg_defaults(&c);
    c.n_bigs = 0;
    assert(!cfg_validate(&c, 2, err, sizeof(err)));
    c.sys.auracast = false;
    assert(cfg_validate(&c, 2, err, sizeof(err)));
    cfg_defaults(&c);
    c.sys.name[0] = 0;
    assert(!cfg_validate(&c, 2, err, sizeof(err)));

    // secrets
    cfg_secrets_t s;
    assert(cfg_parse_secrets("{\"wifi_ssid\":\"home\",\"wifi_pass\":\"12345678\"}", &s, err, sizeof(err)));
    assert(s.has_ssid && s.has_pass && !strcmp(s.wifi_ssid, "home"));
    assert(!cfg_parse_secrets("{\"wifi_pass\":\"short\"}", &s, err, sizeof(err)));
    assert(!cfg_parse_secrets("{}", &s, err, sizeof(err)));
    assert(cfg_parse_secrets("{\"wifi_pass\":\"\"}", &s, err, sizeof(err)) && s.has_pass && !s.wifi_pass[0]);

    puts("cfg_json: ok");
    return 0;
}
