#pragma once
// Runtime configuration edited from the web controller (JSON schema: cfg_json.h).
// Flow: the page writes a config -> parsed + validated into a staged copy ("Apply") ->
// the "save" command stores it in NVS and restarts, because the BIGs are only built at boot
// (big_manager_start()); there is no stop/restart API in out_auracast yet.
// Everything below except the *_enabled() getters runs in the NimBLE host task.
#include <stdbool.h>
#include <stddef.h>
#include "cfg_json.h"

void app_cfg_load(void);   // once, after nvs_flash_init()
bool app_cfg_usb_enabled(void);
bool app_cfg_auracast_enabled(void);
const char *app_cfg_device_name(void);

size_t app_cfg_read_json(char *out, size_t cap);   // staged config (or the running one if nothing staged)
bool app_cfg_write_json(const char *json);         // false: see app_cfg_last_error()
bool app_cfg_write_secrets(const char *json);      // WiFi credentials, applied at once
bool app_cfg_command(const char *cmd);             // "ota" | "reboot" | "save" | "factory"
size_t app_cfg_status_json(char *out, size_t cap);
const char *app_cfg_last_error(void);
void app_cfg_report(const char *msg);              // sets last_error (framing errors etc.)
