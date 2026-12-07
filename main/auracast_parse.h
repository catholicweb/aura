#pragma once
// Pure helpers to decode / describe Auracast advertising data (no ESP-IDF dependency, so they are
// unit-tested on the host: test/host/run.sh). Used by the Auracast scanner (auracast_scan.c) to
// show what a real JBL source transmits, and by out_auracast.c to read hex strings from Kconfig.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Receives one human readable line (no trailing newline).
typedef void (*auracast_emit_fn)(void *ctx, const char *line);

// "57 00 AB:cd-ef" -> bytes. Accepts hex digits, ignores spaces, ':', '-', ',' and "0x" prefixes.
// Returns the number of bytes, or -1 on an odd number of digits, a bad character or overflow.
int auracast_hex_decode(const char *hex, uint8_t *out, size_t cap);

// bytes -> "57 00 AB" (at most cap-1 characters; truncated with "..." if it does not fit).
// Returns the number of characters written (without the terminating 0).
size_t auracast_hex_encode(const uint8_t *d, size_t n, char *out, size_t cap);

// First AD structure of `type` in a sequence of length-type-value structures.
bool auracast_ad_find(const uint8_t *d, size_t n, uint8_t type, const uint8_t **val, size_t *len);
// First Service Data (0x16) structure whose 16-bit UUID is `uuid`; `val` points after the UUID.
bool auracast_ad_find_service16(const uint8_t *d, size_t n, uint16_t uuid, const uint8_t **val,
                                size_t *len);
// Broadcast_ID from the Broadcast Audio Announcement (0x1852) in extended advertising data.
bool auracast_find_broadcast_id(const uint8_t *d, size_t n, uint32_t *id);

// One line per AD structure of an extended advertising payload (Broadcast Audio Announcement,
// Public Broadcast Announcement, name, manufacturer data, appearance, ...).
void auracast_describe_ext_adv(const uint8_t *d, size_t n, auracast_emit_fn emit, void *ctx);

// Periodic advertising payload (AD structures) carrying the Basic Audio Announcement (0x1851):
// presentation delay, subgroups, codec configuration, metadata and BIS indexes.
// Returns false if there is no (valid) BASE in it.
bool auracast_describe_base(const uint8_t *d, size_t n, auracast_emit_fn emit, void *ctx);
