#pragma once
// Configuration exchanged with the web controller (docs/index.html) as JSON, plus validation.
// Pure C (no ESP-IDF calls) so it is unit-tested on the PC: test/host/run.sh.
//
//   {"v":1,
//    "sys":{"name":"aura","usb":true,"auracast":true},
//    "bigs":[{"name":"Aura","lang":"eng","src":0,"rate":48000,"frame_us":10000,"octets":100,
//             "rtn":4,"lat_ms":65,"pd_us":80000,"phy":1,"tx_dbm":127,"enc":false,"code":"",
//             "jbl":true,"bid":0}]}
//
// Unknown keys are ignored (newer web page, older firmware). Keys missing from a BIG keep the
// Interop preset value; keys missing from "sys" keep the value already in the cfg_t.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "big_profile.h"

#define CFG_SCHEMA_VERSION 1
#define CFG_NAME_MAX 21   // BLE device name, 1-20 characters

typedef struct {
    char name[CFG_NAME_MAX];
    bool usb;        // USB audio output on/off
    bool auracast;   // Auracast output on/off
} cfg_sys_t;

typedef struct {
    cfg_sys_t sys;
    big_profile_t bigs[BIG_MAX];
    size_t n_bigs;
} cfg_t;

// Write-only secrets, sent on their own characteristic and never serialized back.
typedef struct {
    char wifi_ssid[33];
    char wifi_pass[65];
    bool has_ssid;
    bool has_pass;
} cfg_secrets_t;

void cfg_defaults(cfg_t *cfg);
// On failure *cfg is left unchanged and err says why.
bool cfg_parse(const char *json, cfg_t *cfg, char *err, size_t cap);
// Checks every field. max_bigs = how many BIGs this firmware build can run.
bool cfg_validate(const cfg_t *cfg, int max_bigs, char *err, size_t cap);
// Returns the JSON length, or 0 if it does not fit in cap.
size_t cfg_serialize(const cfg_t *cfg, char *out, size_t cap);
bool cfg_parse_secrets(const char *json, cfg_secrets_t *s, char *err, size_t cap);
