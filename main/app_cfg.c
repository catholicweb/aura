#include "app_cfg.h"
#include <stdio.h>
#include <string.h>
#include "audio_in.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "ota_github.h"
#include "out_auracast.h"
#include "wifi.h"
#include "esp_timer.h"

static const char *TAG = "app_cfg";
#define NS "aura"          // same namespace as the BIG profiles (big_store.c)
#define KEY_SYS "sys"
#define SYS_VERSION 1

typedef struct {
    uint8_t version;
    uint8_t usb;
    uint8_t auracast;
    char name[CFG_NAME_MAX];
} sys_blob_t;

static cfg_t s_cfg;     // what the web page sees: the staged configuration
static bool s_dirty;    // staged, not saved
static char s_err[96];

static void load_sys(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    sys_blob_t b;
    size_t len = sizeof(b);
    if (nvs_get_blob(h, KEY_SYS, &b, &len) == ESP_OK && len == sizeof(b) && b.version == SYS_VERSION) {
        b.name[sizeof(b.name) - 1] = 0;
        if (b.name[0]) memcpy(s_cfg.sys.name, b.name, sizeof(b.name));
        s_cfg.sys.usb = b.usb;
        s_cfg.sys.auracast = b.auracast;
    }
    nvs_close(h);
}

void app_cfg_load(void)
{
    cfg_defaults(&s_cfg);
    load_sys();
    big_profile_t l[BIG_MAX];
    size_t n = 0;
    if (big_store_load(l, BIG_MAX, &n) == ESP_OK && n > 0) {
        memcpy(s_cfg.bigs, l, n * sizeof(l[0]));
        s_cfg.n_bigs = n;
    }
    ESP_LOGI(TAG, "name '%s', usb %d, auracast %d, %u saved BIG(s)", s_cfg.sys.name, s_cfg.sys.usb,
             s_cfg.sys.auracast, (unsigned)s_cfg.n_bigs);
}

bool app_cfg_usb_enabled(void) { return s_cfg.sys.usb; }
bool app_cfg_auracast_enabled(void) { return s_cfg.sys.auracast; }
const char *app_cfg_device_name(void) { return s_cfg.sys.name; }
const char *app_cfg_last_error(void) { return s_err; }
void app_cfg_report(const char *msg) { snprintf(s_err, sizeof(s_err), "%s", msg); }

size_t app_cfg_read_json(char *out, size_t cap)
{
    if (!s_dirty) {   // nothing staged: show what is really running (Kconfig defaults included)
        big_profile_t act[BIG_MAX];
        size_t n = big_manager_active(act, BIG_MAX);
        if (n) {
            memcpy(s_cfg.bigs, act, n * sizeof(act[0]));
            s_cfg.n_bigs = n;
        }
    }
    return cfg_serialize(&s_cfg, out, cap);
}

bool app_cfg_write_json(const char *json)
{
    cfg_t t = s_cfg;
    s_err[0] = 0;
    if (!cfg_parse(json, &t, s_err, sizeof(s_err))) return false;
    if (!cfg_validate(&t, out_auracast_max_bigs(), s_err, sizeof(s_err))) return false;
    for (size_t i = 0; i < t.n_bigs; i++) {
        const big_profile_t *b = &t.bigs[i];
        audio_source_t *src = audio_in_get(b->source_index);
        if (!src) {
            snprintf(s_err, sizeof(s_err), "BIG %u: audio source %u does not exist", (unsigned)(i + 1),
                     (unsigned)b->source_index);
            return false;
        }
        if (src->sample_rate != b->sample_rate) {   // no resampler yet
            snprintf(s_err, sizeof(s_err), "BIG %u: sample rate must be %u Hz (rate of '%s')",
                     (unsigned)(i + 1), (unsigned)src->sample_rate, src->name);
            return false;
        }
    }
    s_cfg = t;
    s_dirty = true;
    ESP_LOGI(TAG, "configuration staged (%u BIG(s)); 'save' makes it permanent", (unsigned)t.n_bigs);
    return true;
}

bool app_cfg_write_secrets(const char *json)
{
    cfg_secrets_t s;
    s_err[0] = 0;
    if (!cfg_parse_secrets(json, &s, s_err, sizeof(s_err))) return false;
    esp_err_t e = net_set_credentials(s.has_ssid ? s.wifi_ssid : NULL, s.has_pass ? s.wifi_pass : NULL);
    ESP_LOGI(TAG, "WiFi credentials updated (%s)", esp_err_to_name(e));   // never log the values
    memset(&s, 0, sizeof(s));
    if (e != ESP_OK) snprintf(s_err, sizeof(s_err), "could not store WiFi credentials: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

static esp_err_t save(void)
{
    sys_blob_t b = { .version = SYS_VERSION, .usb = s_cfg.sys.usb, .auracast = s_cfg.sys.auracast };
    memcpy(b.name, s_cfg.sys.name, sizeof(b.name));
    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    e = nvs_set_blob(h, KEY_SYS, &b, sizeof(b));
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e == ESP_OK) e = big_store_save(s_cfg.bigs, s_cfg.n_bigs);
    return e;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS((uint32_t)(uintptr_t)arg));   // lets the GATT write response go out
    esp_restart();
}

static void restart_later(uint32_t ms)
{
    xTaskCreate(restart_task, "restart", 2048, (void *)(uintptr_t)ms, 5, NULL);
}

bool app_cfg_command(const char *c)
{
    s_err[0] = 0;
    if (!strcmp(c, "ota")) {
        ota_github_trigger();
        return true;
    }
    if (!strcmp(c, "reboot")) {
        restart_later(500);
        return true;
    }
    if (!strcmp(c, "save")) {
        esp_err_t e = save();
        if (e != ESP_OK) {
            snprintf(s_err, sizeof(s_err), "save failed: %s", esp_err_to_name(e));
            return false;
        }
        s_dirty = false;
        ESP_LOGI(TAG, "configuration saved, restarting");
        restart_later(800);
        return true;
    }
    if (!strcmp(c, "factory")) {   // profiles + sys settings only: WiFi credentials and bonds stay
        nvs_handle_t h;
        esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
        if (e == ESP_OK) {
            e = nvs_erase_all(h);
            if (e == ESP_OK) e = nvs_commit(h);
            nvs_close(h);
        }
        if (e != ESP_OK) {
            snprintf(s_err, sizeof(s_err), "reset failed: %s", esp_err_to_name(e));
            return false;
        }
        ESP_LOGW(TAG, "saved configuration erased, restarting");
        restart_later(800);
        return true;
    }
    snprintf(s_err, sizeof(s_err), "unknown command");
    return false;
}

// Keeps a string safe inside a hand-written JSON string.
static void clean(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    for (; *src && n + 1 < cap; src++)
        dst[n++] = ((unsigned char)*src < 0x20 || *src == '"' || *src == '\\') ? '_' : *src;
    dst[n] = 0;
}

size_t app_cfg_status_json(char *out, size_t cap)
{
    char raw[40], ssid[40], err[100], nm[24], srcs[320];
    net_ssid(raw, sizeof(raw));
    clean(ssid, sizeof(ssid), raw);
    clean(err, sizeof(err), s_err);
    size_t off = 0;
    srcs[0] = 0;
    for (int i = 0; i < audio_in_count(); i++) {
        audio_source_t *s = audio_in_get(i);
        if (!s) continue;
        clean(nm, sizeof(nm), s->name);
        int w = snprintf(srcs + off, sizeof(srcs) - off, "%s{\"i\":%d,\"n\":\"%s\",\"hz\":%u}", off ? "," : "", i,
                         nm, (unsigned)s->sample_rate);
        if (w < 0 || (size_t)w >= sizeof(srcs) - off) {
            srcs[off] = 0;   // drop the entry that did not fit
            break;
        }
        off += (size_t)w;
    }
    int n = snprintf(out, cap,
                     "{\"fw\":\"%s\",\"up\":%u,\"heap\":%u,\"wifi\":\"%s\",\"ssid\":\"%s\",\"ota\":\"%s\","
                     "\"maxbig\":%d,\"dirty\":%s,\"err\":\"%s\",\"src\":[%s]}",
                     esp_app_get_description()->version, (unsigned)(esp_timer_get_time() / 1000000),
                     (unsigned)esp_get_free_heap_size(), net_connected() ? "connected" : "offline", ssid,
                     ota_github_state(), out_auracast_max_bigs(), s_dirty ? "true" : "false", err, srcs);
    return (n < 0 || (size_t)n >= cap) ? 0 : (size_t)n;
}
