#pragma once
// Auracast scanner (diagnostics): listens for Auracast broadcast sources and logs everything they
// advertise, so a real JBL source (e.g. the Flip 7 in Auracast source mode) can be copied.
//   - extended advertising: addresses, PHYs, SID, intervals, every AD structure decoded + raw hex
//   - periodic advertising: the BASE (presentation delay, codec config, metadata, BIS)
// Output is in the 'scan' log tag. Needs CONFIG_AB_AURACAST_SCAN=y.
#include "esp_err.h"

esp_err_t auracast_scan_start(void);
