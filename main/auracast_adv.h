#pragma once
// Pure data builders for the Auracast advertising payloads (no ESP-IDF dependency, so they
// are unit-tested on the host: test/host/run.sh). The BLE backend only has to hand them over.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "big_profile.h"

typedef struct {
    bool jbl_compat;       // add Harman manufacturer data: JBL receivers ignore broadcasts without it
    uint16_t company_id;   // 0x0057 = Harman International (decimal 87)
    uint8_t zero_bytes;    // zero padding before the tag (16 in every known working example)
    uint16_t tail;         // tag written as two bytes, high byte first: 0xDFFD -> DF FD
    bool appearance;       // Appearance = Broadcasting Device (0x0885)
    // Overrides to copy what a real JBL source transmits (the scanner, auracast_scan.c, prints
    // them ready to paste). All default to "not used" (zero).
    const uint8_t *mfg;    // complete value of the manufacturer-data AD, company id little-endian
                           // first; replaces company_id / zero_bytes / tail
    size_t mfg_len;
    const uint8_t *extra;  // complete AD structures appended verbatim at the end
    size_t extra_len;
    bool omit_pba;         // leave out the Public Broadcast Announcement (0x1856)
    bool device_name;      // add Complete Local Name (0x09) = broadcast name, as the Flip 7 does
} auracast_adv_cfg_t;

#define AURACAST_ADV_CFG_JBL_DEFAULT \
    { .jbl_compat = true, .company_id = 0x0057, .zero_bytes = 16, .tail = 0xDFFD, .appearance = true }

// Extended advertising data: Broadcast Audio Announcement (0x1852 + Broadcast_ID), Public
// Broadcast Announcement (0x1856), Broadcast Name, optional Appearance and Harman data.
// Returns the number of bytes written, 0 if it does not fit / invalid.
size_t auracast_build_ext_adv(const big_profile_t *p, uint32_t broadcast_id,
                              const auracast_adv_cfg_t *cfg, uint8_t *out, size_t cap);

// Periodic advertising data: Basic Audio Announcement (0x1851) carrying the BASE for one
// subgroup / one mono BIS with LC3. Handy to cross-check what the BLE stack generates.
// `context` = Streaming_Audio_Contexts bitfield (0x0004 Media, 0x0001 Unspecified, 0x0005 both).
size_t auracast_build_base(const big_profile_t *p, uint8_t *out, size_t cap, uint16_t context);

// Stable 24-bit Broadcast_ID derived from the Bluetooth MAC and the BIG index (never 0).
uint32_t auracast_broadcast_id(const uint8_t mac[6], uint8_t big_index);
