// See ble_host.h. Based on ESP-IDF v6.1 examples/bluetooth/esp_ble_audio (common_components
// example_init + bap/broadcast_source/main/nimble/adv.c), SPDX-License-Identifier: Apache-2.0.
#include "ble_host.h"
#include <stdbool.h>
#include "cfg_gatt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "esp_ble_audio_common_api.h"
#include "sdkconfig.h"

static const char *TAG = "ble_host";
static SemaphoreHandle_t s_sync_sem;
static bool s_up;

#define ADV_INTERVAL_MS CONFIG_AB_AURACAST_ADV_INTERVAL_MS
#define PER_ADV_INTERVAL_MS CONFIG_AB_AURACAST_PER_ADV_INTERVAL_MS

static void on_reset(int reason) { ESP_LOGW(TAG, "host reset, reason %d", reason); }

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);   // public address
    if (rc) ESP_LOGE(TAG, "ensure_addr failed: %d", rc);
    xSemaphoreGive(s_sync_sem);
}

static void host_task(void *param)
{
    nimble_port_run();   // returns only on nimble_port_stop()
    nimble_port_freertos_deinit();
}

esp_err_t ble_host_start(void)
{
    if (s_up) return ESP_OK;
    s_sync_sem = xSemaphoreCreateBinary();
    if (!s_sync_sem) return ESP_ERR_NO_MEM;

    esp_err_t e = nimble_port_init();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: %s", esp_err_to_name(e));
        return e;
    }
#if CONFIG_AB_CFG_GATT
    // Security settings must be in place before the host task starts. The GATT service itself is added
    // after esp_ble_audio_common_init() below: that call rebuilds the GATT table.
    if (cfg_gatt_init() != ESP_OK) ESP_LOGW(TAG, "config GATT server not available");
#endif
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(host_task);
    if (xSemaphoreTake(s_sync_sem, pdMS_TO_TICKS(5000)) != pdTRUE) {
        ESP_LOGE(TAG, "host did not sync");
        return ESP_ERR_TIMEOUT;
    }
    e = esp_ble_audio_common_init(NULL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_ble_audio_common_init: %s", esp_err_to_name(e));
        return e;
    }
#if CONFIG_AB_CFG_GATT
    if (cfg_gatt_add_services() != ESP_OK) ESP_LOGW(TAG, "config GATT server not available");
#endif
    s_up = true;
    return ESP_OK;
}

static bool s_audio_started;

esp_err_t ble_host_audio_start(void)
{
    if (s_audio_started) return ESP_OK;   // a second ble_gatts_start() would drop the services again
    esp_err_t e = esp_ble_audio_common_start(NULL);
    if (e == ESP_OK) s_audio_started = true;
    return e;
}

static int gap_event_cb(struct ble_gap_event *event, void *arg) { return 0; }

static esp_err_t mbuf_set(const uint8_t *d, size_t n, struct os_mbuf **out)
{
    struct os_mbuf *m = os_msys_get_pkthdr(n, 0);
    if (!m) return ESP_ERR_NO_MEM;
    if (os_mbuf_append(m, d, n)) {
        os_mbuf_free_chain(m);
        return ESP_ERR_NO_MEM;
    }
    *out = m;
    return ESP_OK;
}

esp_err_t ble_host_adv_start(uint8_t handle, uint8_t sid, const uint8_t *ext_data, size_t ext_len,
                             const uint8_t *per_data, size_t per_len, int8_t tx_power_dbm)
{
    struct ble_gap_ext_adv_params ep = { 0 };
    struct ble_gap_periodic_adv_params pp = { 0 };
    struct os_mbuf *m;
    int rc;

    ep.connectable = 0;
    ep.scannable = 0;
    ep.legacy_pdu = 0;
    ep.own_addr_type = BLE_OWN_ADDR_PUBLIC;
    ep.primary_phy = BLE_HCI_LE_PHY_1M;
#if CONFIG_AB_AURACAST_ADV_SECONDARY_PHY_1M
    ep.secondary_phy = BLE_HCI_LE_PHY_1M;
#else
    ep.secondary_phy = BLE_HCI_LE_PHY_2M;
#endif
    ep.tx_power = tx_power_dbm;
    ep.sid = sid;
    ep.itvl_min = BLE_GAP_ADV_ITVL_MS(ADV_INTERVAL_MS);
    ep.itvl_max = BLE_GAP_ADV_ITVL_MS(ADV_INTERVAL_MS);
    if ((rc = ble_gap_ext_adv_configure(handle, &ep, NULL, gap_event_cb, NULL))) {
        ESP_LOGE(TAG, "ext_adv_configure(%u): %d", handle, rc);
        return ESP_FAIL;
    }
    if (mbuf_set(ext_data, ext_len, &m) != ESP_OK) return ESP_ERR_NO_MEM;
    if ((rc = ble_gap_ext_adv_set_data(handle, m))) {   // consumes the mbuf
        ESP_LOGE(TAG, "ext_adv_set_data(%u): %d", handle, rc);
        return ESP_FAIL;
    }

    pp.include_tx_power = 0;
    pp.itvl_min = BLE_GAP_PERIODIC_ITVL_MS(PER_ADV_INTERVAL_MS);
    pp.itvl_max = BLE_GAP_PERIODIC_ITVL_MS(PER_ADV_INTERVAL_MS);
    if ((rc = ble_gap_periodic_adv_configure(handle, &pp))) {
        ESP_LOGE(TAG, "periodic_adv_configure(%u): %d", handle, rc);
        return ESP_FAIL;
    }
    if (mbuf_set(per_data, per_len, &m) != ESP_OK) return ESP_ERR_NO_MEM;
    if ((rc = ble_gap_periodic_adv_set_data(handle, m))) {
        ESP_LOGE(TAG, "periodic_adv_set_data(%u): %d", handle, rc);
        return ESP_FAIL;
    }
    if ((rc = ble_gap_periodic_adv_start(handle))) {
        ESP_LOGE(TAG, "periodic_adv_start(%u): %d", handle, rc);
        return ESP_FAIL;
    }
    if ((rc = ble_gap_ext_adv_start(handle, 0, 0))) {
        ESP_LOGE(TAG, "ext_adv_start(%u): %d", handle, rc);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "advertising set %u started (sid %u, secondary PHY %u, adv %d ms, periodic %d ms)",
             handle, sid, ep.secondary_phy, ADV_INTERVAL_MS, PER_ADV_INTERVAL_MS);
    return ESP_OK;
}

esp_err_t ble_host_adv_stop(uint8_t handle)
{
    ble_gap_periodic_adv_stop(handle);
    return ble_gap_ext_adv_stop(handle) ? ESP_FAIL : ESP_OK;
}
