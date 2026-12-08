#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
esp_err_t net_start(void);
bool net_wait_ip(uint32_t timeout_ms);
bool net_connected(void);                    // has an IP right now
void net_ssid(char *out, size_t cap);        // configured SSID, "" if Wi-Fi is not running
// Stores new credentials in NVS (NULL = keep the old one) and reconnects at once.
// Note: a build with CONFIG_AB_WIFI_SSID set rewrites NVS from Kconfig at every boot.
esp_err_t net_set_credentials(const char *ssid, const char *pass);
