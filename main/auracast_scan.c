// Auracast scanner, see auracast_scan.h. Runs entirely in the NimBLE host task (GAP callback) plus
// one esp_timer for the sync timeout and the periodic status line.
#include "auracast_scan.h"
#include <stdio.h>
#include <string.h>
#include "auracast_parse.h"
#include "ble_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "sdkconfig.h"

static const char *TAG = "scan";

#define MAX_SEEN 12
#define SYNC_TIMEOUT_US (12 * 1000000LL)
#define STATUS_PERIOD_US (10 * 1000000LL)
#define HEARTBEAT_US (30 * 1000000LL)
#define MAX_SYNC_TRIES 3

typedef struct {
    bool used;
    ble_addr_t addr;
    uint8_t sid;
    uint32_t hash;          // of the last extended advertising payload
    int64_t last_log_us;
    bool base_done;         // BASE already dumped for this payload
    uint8_t sync_tries;
    int8_t rssi;
} seen_t;

static seen_t s_seen[MAX_SEEN];
static int s_sync_idx = -1;                 // entry whose periodic train we are syncing to
static bool s_syncing;                      // create issued, no result yet
static int32_t s_sync_handle = -1;          // established sync, -1 = none
static esp_timer_handle_t s_timer;
static int64_t s_sync_started_us;
static volatile uint32_t s_n_reports, s_n_auracast, s_n_jbl;

static void emit_line(void *ctx, const char *line) { ESP_LOGI(TAG, "    %s", line); }

static uint32_t fnv(const uint8_t *d, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= d[i]; h *= 16777619u; }
    return h;
}

static void addr_str(const ble_addr_t *a, char *out)   // NimBLE stores the address LSB first
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a->val[5], a->val[4], a->val[3], a->val[2],
             a->val[1], a->val[0]);
}

static seen_t *find_seen(const ble_addr_t *a, uint8_t sid, bool create)
{
    seen_t *free_slot = NULL, *oldest = &s_seen[0];
    for (int i = 0; i < MAX_SEEN; i++) {
        seen_t *s = &s_seen[i];
        if (s->used && s->sid == sid && s->addr.type == a->type && !memcmp(s->addr.val, a->val, 6)) return s;
        if (!s->used && !free_slot) free_slot = s;
        if (s->used && s->last_log_us < oldest->last_log_us) oldest = s;
    }
    if (!create) return NULL;
    seen_t *s = free_slot ? free_slot : oldest;
    if (!free_slot && s_sync_idx == (int)(s - s_seen)) s_sync_idx = -1;
    memset(s, 0, sizeof(*s));
    s->used = true;
    s->addr = *a;
    s->sid = sid;
    return s;
}

// ---- periodic sync (to read the BASE) --------------------------------------------------
static int gap_cb(struct ble_gap_event *ev, void *arg);

static void try_sync(seen_t *s)
{
    if (s_syncing || s_sync_handle >= 0 || s->sync_tries >= MAX_SYNC_TRIES) return;
    struct ble_gap_periodic_sync_params p = { 0 };
    p.skip = 0;
    p.sync_timeout = 1000;   // x 10 ms
    int rc = ble_gap_periodic_adv_sync_create(&s->addr, s->sid, &p, gap_cb, NULL);
    if (rc) {
        ESP_LOGD(TAG, "sync_create: %d", rc);
        return;
    }
    s->sync_tries++;
    s_sync_idx = (int)(s - s_seen);
    s_syncing = true;
    s_sync_started_us = esp_timer_get_time();
}

static void sync_done(void)
{
    s_syncing = false;
    s_sync_handle = -1;
    s_sync_idx = -1;
}

static void timer_cb(void *arg)
{
    int64_t now = esp_timer_get_time();
    if (s_syncing && now - s_sync_started_us > SYNC_TIMEOUT_US) {
        ESP_LOGW(TAG, "periodic sync timed out, cancelling");
        ble_gap_periodic_adv_sync_create_cancel();
    }
    static int64_t last_status;
    if (now - last_status >= STATUS_PERIOD_US) {
        last_status = now;
        if (!s_n_auracast)
            ESP_LOGI(TAG, "scanning... %u extended reports, no Auracast source yet. Put the Flip 7 in "
                          "Auracast SOURCE mode (play music, then press its Auracast button)",
                     (unsigned)s_n_reports);
        else
            ESP_LOGI(TAG, "scanning... %u extended reports, %u from Auracast sources", (unsigned)s_n_reports,
                     (unsigned)s_n_auracast);
    }
}

// ---- reports -------------------------------------------------------------------------
static bool is_jbl_like(const uint8_t *d, size_t n)
{
    const uint8_t *v;
    size_t l;
    if (auracast_ad_find(d, n, 0xFF, &v, &l) && l >= 2 &&
        (uint16_t)(v[0] | (v[1] << 8)) == CONFIG_AB_AURACAST_JBL_COMPANY_ID)
        return true;
    for (uint8_t t = 0x08; t <= 0x09; t++) {
        if (auracast_ad_find(d, n, t, &v, &l)) {
            for (size_t i = 0; i + 2 < l; i++)
                if ((v[i] | 0x20) == 'j' && (v[i + 1] | 0x20) == 'b' && (v[i + 2] | 0x20) == 'l') return true;
        }
    }
    return false;
}

static void log_ext_adv(seen_t *s, const struct ble_gap_ext_disc_desc *d, bool auracast)
{
    char a[18];
    addr_str(&d->addr, a);
    ESP_LOGI(TAG, "==== %s %s (addr type %u) sid %u rssi %d dBm ====", auracast ? "AURACAST SOURCE" : "JBL-like device",
             a, d->addr.type, d->sid, d->rssi);
    ESP_LOGI(TAG, "  PHY primary %u / secondary %u (1=1M 2=2M 3=Coded), tx power %d, props 0x%02X, data %u B%s",
             d->prim_phy, d->sec_phy, d->tx_power, d->props, d->length_data,
             d->data_status == BLE_GAP_EXT_ADV_DATA_STATUS_COMPLETE ? "" : " (INCOMPLETE/TRUNCATED)");
    if (d->periodic_adv_itvl) {
        unsigned q = d->periodic_adv_itvl * 125;   // x 1.25 ms, in 1/100 ms
        ESP_LOGI(TAG, "  periodic advertising interval %u.%02u ms", q / 100, q % 100);
    } else {
        ESP_LOGI(TAG, "  no periodic advertising");
    }
    auracast_describe_ext_adv(d->data, d->length_data, emit_line, NULL);
    ESP_LOGI(TAG, "  raw advertising data:");
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, d->data, d->length_data, ESP_LOG_INFO);
}

static void on_ext_disc(const struct ble_gap_ext_disc_desc *d)
{
    s_n_reports++;
    if (d->data_status != BLE_GAP_EXT_ADV_DATA_STATUS_COMPLETE && d->data_status != BLE_GAP_EXT_ADV_DATA_STATUS_INCOMPLETE)
        return;
    const uint8_t *v;
    size_t l;
    bool auracast = auracast_ad_find_service16(d->data, d->length_data, 0x1852, &v, &l);
    bool jbl = !auracast && is_jbl_like(d->data, d->length_data);
#if CONFIG_AB_AURACAST_SCAN_ALL
    bool show = true;
#else
    bool show = auracast || jbl;
#endif
    if (!show) return;
    if (auracast) s_n_auracast++;

    seen_t *s = find_seen(&d->addr, d->sid, true);
    uint32_t h = fnv(d->data, d->length_data);
    int64_t now = esp_timer_get_time();
    s->rssi = d->rssi;
    if (h != s->hash || !s->last_log_us) {
        if (jbl) s_n_jbl++;
        s->hash = h;
        s->last_log_us = now;
        s->base_done = false;
        log_ext_adv(s, d, auracast);
    } else if (now - s->last_log_us > HEARTBEAT_US) {
        s->last_log_us = now;
        char a[18];
        addr_str(&d->addr, a);
        ESP_LOGI(TAG, "still seeing %s sid %u rssi %d dBm", a, d->sid, d->rssi);
    }
    if (auracast && d->periodic_adv_itvl && !s->base_done) try_sync(s);
}

static void on_sync(const struct ble_gap_event *ev)
{
    s_syncing = false;
    if (ev->periodic_sync.status) {
        ESP_LOGW(TAG, "periodic sync failed, status %u", ev->periodic_sync.status);
        s_sync_idx = -1;
        return;
    }
    s_sync_handle = ev->periodic_sync.sync_handle;
    ESP_LOGI(TAG, "periodic sync established (handle %u, PHY %u, interval %u x1.25 ms), waiting for the BASE...",
             ev->periodic_sync.sync_handle, ev->periodic_sync.adv_phy, ev->periodic_sync.per_adv_ival);
}

static void on_report(const struct ble_gap_event *ev)
{
    const typeof(ev->periodic_report) *r = &ev->periodic_report;
    if ((int32_t)r->sync_handle != s_sync_handle) return;
    if (r->data_status != 0 /* BLE_HCI_PERIODIC_DATA_STATUS_COMPLETE */) return;
    if (s_sync_idx < 0) return;
    ESP_LOGI(TAG, "  periodic data (%u B, rssi %d dBm):", r->data_length, r->rssi);
    if (!auracast_describe_base(r->data, r->data_length, emit_line, NULL)) {
        ESP_LOGI(TAG, "    (no BASE in this report)");
        return;
    }
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, r->data, r->data_length, ESP_LOG_INFO);
    s_seen[s_sync_idx].base_done = true;
    ble_gap_periodic_adv_sync_terminate(r->sync_handle);   // PERIODIC_SYNC_LOST follows
}

static int gap_cb(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_EXT_DISC: on_ext_disc(&ev->ext_disc); break;
    case BLE_GAP_EVENT_PERIODIC_SYNC: on_sync(ev); break;
    case BLE_GAP_EVENT_PERIODIC_REPORT: on_report(ev); break;
    case BLE_GAP_EVENT_PERIODIC_SYNC_LOST: sync_done(); break;
    case BLE_GAP_EVENT_DISC_COMPLETE: {
        struct ble_gap_disc_params p = { 0 };
        p.passive = 1; p.itvl = 160; p.window = 160;
        ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &p, gap_cb, NULL);
        break;
    }
    default: break;
    }
    return 0;
}

esp_err_t auracast_scan_start(void)
{
    esp_err_t e = ble_host_start();
    if (e != ESP_OK) return e;

    const esp_timer_create_args_t ta = { .callback = timer_cb, .name = "scan" };
    if (!s_timer && (e = esp_timer_create(&ta, &s_timer)) != ESP_OK) return e;
    esp_timer_start_periodic(s_timer, 1000000);

    struct ble_gap_disc_params p = { 0 };
    p.passive = 1;     // we only listen; no scan requests
    p.itvl = 160;      // 100 ms
    p.window = 160;    // 100 ms: continuous
    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &p, gap_cb, NULL);
    if (rc) {
        ESP_LOGE(TAG, "ble_gap_disc failed: %d", rc);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Auracast scanner running: put the Flip 7 in Auracast SOURCE mode and read this log");
    return ESP_OK;
}
