// OTA from GitHub Releases.
// Polls https://github.com/<repo>/releases/latest/download/manifest.json
// manifest: {"version":"1.2.3","url":"https://github.com/<repo>/releases/download/v1.2.3/firmware.bin"}
#include "ota_github.h"
#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "wifi.h"

static const char *TAG = "ota";
static TaskHandle_t s_task;
static const char *s_state = "idle";

typedef struct { char buf[512]; size_t len; } body_t;
static body_t s_body;

static esp_err_t on_http(esp_http_client_event_t *e)
{
    switch (e->event_id) {
    case HTTP_EVENT_ON_CONNECTED:
    case HTTP_EVENT_REDIRECT:
        s_body.len = 0;
        s_body.buf[0] = 0;
        break;
    case HTTP_EVENT_ON_DATA: {
        size_t n = e->data_len;
        if (s_body.len + n >= sizeof(s_body.buf)) n = sizeof(s_body.buf) - 1 - s_body.len;
        memcpy(s_body.buf + s_body.len, e->data, n);
        s_body.len += n;
        s_body.buf[s_body.len] = 0;
        break;
    }
    default:
        break;
    }
    return ESP_OK;
}

// Minimal extractor for our own flat manifest (avoids a cJSON dependency).
static bool json_get(const char *j, const char *key, char *out, size_t cap)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(j, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p = strchr(p, '"');
    if (!p) return false;
    p++;
    const char *q = strchr(p, '"');
    if (!q || (size_t)(q - p) >= cap) return false;
    memcpy(out, p, q - p);
    out[q - p] = 0;
    return true;
}

static bool is_newer(const char *cand, const char *cur)
{
    int a1 = 0, a2 = 0, a3 = 0, b1 = 0, b2 = 0, b3 = 0;
    sscanf(cand, "%d.%d.%d", &a1, &a2, &a3);
    sscanf(cur, "%d.%d.%d", &b1, &b2, &b3);
    return (a1 * 1000000L + a2 * 1000L + a3) > (b1 * 1000000L + b2 * 1000L + b3);
}

static void check_once(void)
{
    s_state = "checking";
    char url[192];
    snprintf(url, sizeof(url),
             "https://github.com/%s/releases/latest/download/manifest.json", CONFIG_AB_OTA_REPO);

    s_body.len = 0;
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_http,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 4096,      // GitHub response headers are large
        .buffer_size_tx = 4096,   // the redirect request carries GitHub's long signed URL (default 512 -> "Out of buffer")
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "manifest fetch failed (err=%s, http=%d)", esp_err_to_name(err), status);
        s_state = "fetch failed";
        return;
    }

    char ver[32], fw[200];
    if (!json_get(s_body.buf, "version", ver, sizeof(ver)) ||
        !json_get(s_body.buf, "url", fw, sizeof(fw))) {
        ESP_LOGW(TAG, "bad manifest");
        s_state = "bad manifest";
        return;
    }

    const char *cur = esp_app_get_description()->version;
    if (!is_newer(ver, cur)) {
        ESP_LOGI(TAG, "up to date (running %s, latest %s)", cur, ver);
        s_state = "up to date";
        return;
    }

    // A version that was rolled back before must not be installed again (auto-deploy would
    // otherwise loop: update -> rollback -> update...). A newer version is tried normally.
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t bad_desc;
    if (bad && esp_ota_get_partition_description(bad, &bad_desc) == ESP_OK &&
        strcmp(bad_desc.version, ver) == 0) {
        ESP_LOGW(TAG, "version %s was rolled back before, skipping", ver);
        s_state = "rolled back before";
        return;
    }

    ESP_LOGI(TAG, "updating %s -> %s", cur, ver);
    s_state = "updating";
    esp_http_client_config_t http = {
        .url = fw,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = 4096,
        .buffer_size_tx = 4096,   // same redirect to release-assets.githubusercontent.com
        .keep_alive_enable = true,
    };
    esp_https_ota_config_t ota = { .http_config = &http };
    err = esp_https_ota(&ota);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "OTA ok, rebooting");
        esp_restart();
    }
    ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
    s_state = "failed";
}

static void ota_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    for (;;) {
        if (net_wait_ip(10000)) check_once();
        else s_state = "no network";
        // Sleep until the next periodic check, or until the web controller asks for one now.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CONFIG_AB_OTA_INTERVAL_MIN * 60 * 1000));
    }
}

void ota_github_start(void)
{
#if CONFIG_AB_OTA_ENABLED
    xTaskCreate(ota_task, "ota_github", 8192, NULL, 5, &s_task);
#else
    s_state = "disabled";
    ESP_LOGW(TAG, "OTA disabled");
#endif
}

void ota_github_trigger(void)
{
    if (!s_task) return;
    s_state = "queued";
    xTaskNotifyGive(s_task);
}

const char *ota_github_state(void) { return s_state; }
