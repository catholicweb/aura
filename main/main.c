#include "app_cfg.h"
#include "audio_in.h"
#include "auracast_scan.h"
#include "big_profile.h"
#include "cfg_gatt.h"
#include "out_auracast.h"
#include "usb_out.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "nvs_flash.h"
#include "ota_github.h"
#include "sdkconfig.h"
#include "wifi.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t r = nvs_flash_init();
    if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        r = nvs_flash_init();
    }
    ESP_ERROR_CHECK(r);
    app_cfg_load();   // settings saved from the web controller (USB / Auracast on-off, device name)

    ESP_LOGI(TAG, "audio_bridge v%s", esp_app_get_description()->version);
#if CONFIG_AB_WIFI_ENABLED
    ESP_ERROR_CHECK(net_start());
    bool online = net_wait_ip(60000);
#else
    ESP_LOGW(TAG, "Wi-Fi disabled (CONFIG_AB_WIFI_ENABLED=n): no OTA, radio used by Bluetooth only");
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    bool online = true;   // nothing to wait for; do not roll back a freshly flashed image
#endif

    // Rollback guard: a freshly OTA'd image must get an IP within 60 s,
    // otherwise the bootloader returns to the previous working image.
    esp_ota_img_states_t st;
    const esp_partition_t *p = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(p, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        if (online) {
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGI(TAG, "new image confirmed");
        } else {
            ESP_LOGE(TAG, "no network on new image, rolling back");
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    }

#if CONFIG_AB_WIFI_ENABLED
    ota_github_start();
#endif

    // Audio must never block OTA: only log if capture is unavailable.
    esp_err_t a = audio_in_start();
    if (a != ESP_OK) ESP_LOGW(TAG, "audio capture not running: %s", esp_err_to_name(a));
#if CONFIG_AB_AURACAST_ENABLED && !(CONFIG_AB_AURACAST_SCAN && CONFIG_AB_AURACAST_SCAN_ONLY)
    if (a != ESP_OK) {
        ESP_LOGW(TAG, "Auracast: NOT started (no audio capture)");
    } else if (!app_cfg_auracast_enabled()) {
        ESP_LOGW(TAG, "Auracast: switched off in the saved configuration (web controller)");
    } else {
        ESP_LOGI(TAG, "Auracast: starting...");
        esp_err_t b = big_manager_start();
        if (b != ESP_OK) ESP_LOGE(TAG, "Auracast: NOT running: %s", esp_err_to_name(b));
        else ESP_LOGI(TAG, "Auracast: started (see 'auracast' log lines for per-BIG state)");
    }
#elif !CONFIG_AB_AURACAST_SCAN
    ESP_LOGW(TAG, "Auracast: DISABLED. Set CONFIG_AB_AURACAST_ENABLED=y (idf.py menuconfig > Audio Bridge, "
                  "or sdkconfig.local + delete sdkconfig) and rebuild");
#endif
    // Diagnostics: after the broadcast sources (if any) so the BLE stack starts in the same order.
#if CONFIG_AB_AURACAST_SCAN
#if !CONFIG_AB_AURACAST_SCAN_ONLY
    ESP_LOGW(TAG, "Scanner and broadcast run together and share the radio: advertising can become less "
                  "reliable. Set CONFIG_AB_AURACAST_SCAN=n to test whether a speaker sees the stream.");
#endif
    {
        esp_err_t sc = auracast_scan_start();
        if (sc != ESP_OK) ESP_LOGE(TAG, "Auracast scanner NOT running: %s", esp_err_to_name(sc));
    }
#endif
#if CONFIG_AB_USB_ENABLED
    if (a == ESP_OK && app_cfg_usb_enabled()) {
        esp_err_t u = usb_out_start();
        if (u != ESP_OK) ESP_LOGE(TAG, "USB output NOT running: %s", esp_err_to_name(u));
    }
#endif
#if CONFIG_AB_CFG_GATT
    // Last: the web controller must never delay audio. ble_host_start() is idempotent.
    esp_err_t g = cfg_gatt_start();
    if (g != ESP_OK) ESP_LOGW(TAG, "config GATT server NOT running: %s", esp_err_to_name(g));
#endif
    // TODO: DSP...
}
