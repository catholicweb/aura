#include "wifi.h"
#include <string.h>
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "wifi";
#define NVS_NS "wifi"

// Wi-Fi credentials live in NVS, which an OTA update does not touch (the app partitions change,
// the NVS partition does not). Images built by CI have empty CONFIG_AB_WIFI_* values, so they
// must read what an earlier USB-flashed local build stored.
//  - Kconfig SSID set (local build): saved to NVS when it differs, then used.
//  - Kconfig SSID empty (CI/OTA build): taken from NVS.
static void load_creds(char *ssid, size_t ssid_cap, char *pass, size_t pass_cap)
{
    ssid[0] = pass[0] = 0;
    nvs_handle_t h;
    if (CONFIG_AB_WIFI_SSID[0]) {
        strlcpy(ssid, CONFIG_AB_WIFI_SSID, ssid_cap);
        strlcpy(pass, CONFIG_AB_WIFI_PASS, pass_cap);
        if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            char old_s[33] = "", old_p[65] = "";
            size_t ls = sizeof(old_s), lp = sizeof(old_p);
            nvs_get_str(h, "ssid", old_s, &ls);
            nvs_get_str(h, "pass", old_p, &lp);
            if (strcmp(old_s, ssid) || strcmp(old_p, pass)) {
                if (nvs_set_str(h, "ssid", ssid) == ESP_OK && nvs_set_str(h, "pass", pass) == ESP_OK &&
                    nvs_commit(h) == ESP_OK)
                    ESP_LOGI(TAG, "credentials for '%s' saved to NVS (they survive OTA updates)", ssid);
                else
                    ESP_LOGW(TAG, "could not save credentials to NVS");
            }
            nvs_close(h);
        }
        return;
    }
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t ls = ssid_cap, lp = pass_cap;
        if (nvs_get_str(h, "ssid", ssid, &ls) != ESP_OK) ssid[0] = 0;
        if (nvs_get_str(h, "pass", pass, &lp) != ESP_OK) pass[0] = 0;
        nvs_close(h);
    }
    if (ssid[0]) ESP_LOGI(TAG, "using credentials for '%s' from NVS", ssid);
    else ESP_LOGE(TAG, "no Wi-Fi credentials: build once over USB with CONFIG_AB_WIFI_SSID/PASS set "
                       "(sdkconfig.local) so they are stored in NVS");
}

#define GOT_IP_BIT BIT0
static EventGroupHandle_t s_ev;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_ev, GOT_IP_BIT);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_ev, GOT_IP_BIT);
    }
}

esp_err_t net_start(void)
{
    s_ev = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t wc = {0};
    char ssid[33], pass[65];
    load_creds(ssid, sizeof(ssid), pass, sizeof(pass));
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pass, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    return esp_wifi_start();
}

bool net_wait_ip(uint32_t timeout_ms)
{
    return xEventGroupWaitBits(s_ev, GOT_IP_BIT, pdFALSE, pdTRUE,
                               pdMS_TO_TICKS(timeout_ms)) & GOT_IP_BIT;
}

bool net_connected(void)
{
    return s_ev && (xEventGroupGetBits(s_ev) & GOT_IP_BIT);
}

void net_ssid(char *out, size_t cap)
{
    out[0] = 0;
    if (!s_ev) return;
    wifi_config_t wc;
    if (esp_wifi_get_config(WIFI_IF_STA, &wc) == ESP_OK) strlcpy(out, (const char *)wc.sta.ssid, cap);
}

esp_err_t net_set_credentials(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    if (ssid) e = nvs_set_str(h, "ssid", ssid);
    if (e == ESP_OK && pass) e = nvs_set_str(h, "pass", pass);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK || !s_ev) return e;   // s_ev == NULL: Wi-Fi not started, NVS is read at the next boot
    wifi_config_t wc;
    if (esp_wifi_get_config(WIFI_IF_STA, &wc) != ESP_OK) return ESP_OK;
    if (ssid) strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    if (pass) strlcpy((char *)wc.sta.password, pass, sizeof(wc.sta.password));
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_wifi_disconnect();   // on_event() reconnects with the new settings
    return ESP_OK;
}
