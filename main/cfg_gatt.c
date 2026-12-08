// GATT config server. Service 7a1c0000-4a3b-4c2d-9e6f-7a8b9c0d1e2f, characteristics 7a1c0001..4:
//   0001 CONFIG  read/write  JSON (cfg_json.h)
//   0002 COMMAND write       "ota" | "reboot" | "save" | "factory"
//   0003 STATUS  read        JSON (polled by the page)
//   0004 SECRETS write       JSON {"wifi_ssid","wifi_pass"}, never readable
// Writes to CONFIG and SECRETS are framed: first byte 3 = whole message, 1 = first chunk,
// 0 = middle chunk, 2 = last chunk, then the payload.
#include "cfg_gatt.h"
#include <string.h>
#include "app_cfg.h"
#include "ble_host.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "host/ble_hs.h"
#include "sdkconfig.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"

// Defined in NimBLE's store/config component but not declared in any public header
// (the ESP-IDF NimBLE examples declare it by hand too). GCC 14 treats the implicit
// declaration as an error.
void ble_store_config_init(void);

static const char *TAG = "cfg_gatt";

#define ADV_HANDLE 2   // sets 0 and 1 belong to the BIGs (out_auracast.c: adv_handle = big_idx)

#define CFG_UUID(n) BLE_UUID128_DECLARE(0x2f, 0x1e, 0x0d, 0x9c, 0x8b, 0x7a, 0x6f, 0x9e, 0x2d, 0x4c, 0x3b, 0x4a, (n), 0x00, 0x1c, 0x7a)
static const uint8_t s_svc_uuid_le[16] = { 0x2f, 0x1e, 0x0d, 0x9c, 0x8b, 0x7a, 0x6f, 0x9e,
                                           0x2d, 0x4c, 0x3b, 0x4a, 0x00, 0x00, 0x1c, 0x7a };

#if CONFIG_AB_CFG_PAIRING
#define F_R (BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_AUTHEN)
#define F_W (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_AUTHEN)
#else
#define F_R BLE_GATT_CHR_F_READ
#define F_W BLE_GATT_CHR_F_WRITE
#endif

enum { CH_CFG, CH_CMD, CH_ST, CH_SEC };

typedef struct {
    char buf[1536];
    size_t len;
    bool open;
} rx_t;
static rx_t s_rx_cfg, s_rx_sec;
static char s_tx[1536];   // only the NimBLE host task touches these buffers

// 1 = message complete, 0 = more chunks expected, -1 = framing error / too large
static int rx_frame(rx_t *r, struct os_mbuf *om)
{
    uint8_t in[520];
    uint16_t n = 0;
    if (ble_hs_mbuf_to_flat(om, in, sizeof(in), &n) != 0 || n < 2) return -1;
    size_t plen = n - 1u;
    uint8_t flag = in[0];
    if (flag == 1 || flag == 3) {
        r->len = 0;
        r->open = true;
    } else if ((flag != 0 && flag != 2) || !r->open) {
        r->open = false;
        return -1;
    }
    if (r->len + plen >= sizeof(r->buf)) {
        r->open = false;
        return -1;
    }
    memcpy(r->buf + r->len, in + 1, plen);
    r->len += plen;
    r->buf[r->len] = 0;
    if (flag == 1 || flag == 0) return 0;
    r->open = false;
    return 1;
}

static int chr_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    bool rd = ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR;
    switch ((int)(intptr_t)arg) {
    case CH_CFG:
    case CH_ST: {
        if (!rd) {
            if ((int)(intptr_t)arg == CH_ST) return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
            int r = rx_frame(&s_rx_cfg, ctxt->om);
            if (r < 0) {
                app_cfg_report("bad write framing, or message too large");
                return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
            }
            if (r == 1 && !app_cfg_write_json(s_rx_cfg.buf)) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
            return 0;
        }
        size_t n = (int)(intptr_t)arg == CH_CFG ? app_cfg_read_json(s_tx, sizeof(s_tx))
                                                : app_cfg_status_json(s_tx, sizeof(s_tx));
        if (!n) return BLE_ATT_ERR_UNLIKELY;
        return os_mbuf_append(ctxt->om, s_tx, n) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    case CH_SEC: {
        int r = rx_frame(&s_rx_sec, ctxt->om);
        bool ok = true;
        if (r < 0) {
            app_cfg_report("bad write framing, or message too large");
            ok = false;
        } else if (r == 1) {
            ok = app_cfg_write_secrets(s_rx_sec.buf);
        }
        if (r != 0) memset(&s_rx_sec, 0, sizeof(s_rx_sec));   // the password must not stay in RAM
        return ok ? 0 : BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    }
    case CH_CMD: {
        char c[16];
        uint16_t n = 0;
        if (ble_hs_mbuf_to_flat(ctxt->om, c, sizeof(c) - 1, &n) != 0) {
            app_cfg_report("command too long");
            return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
        }
        c[n] = 0;
        return app_cfg_command(c) ? 0 : BLE_ATT_ERR_VALUE_NOT_ALLOWED;
    }
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = CFG_UUID(0x00),
        .characteristics = (struct ble_gatt_chr_def[]){
            { .uuid = CFG_UUID(0x01), .access_cb = chr_access, .arg = (void *)(intptr_t)CH_CFG, .flags = F_R | F_W },
            { .uuid = CFG_UUID(0x02), .access_cb = chr_access, .arg = (void *)(intptr_t)CH_CMD, .flags = F_W },
            { .uuid = CFG_UUID(0x03), .access_cb = chr_access, .arg = (void *)(intptr_t)CH_ST, .flags = F_R },
            { .uuid = CFG_UUID(0x04), .access_cb = chr_access, .arg = (void *)(intptr_t)CH_SEC, .flags = F_W },
            { 0 },
        },
    },
    { 0 },
};

// ------------------------------------------------------------------ advertising + connection events
static void adv_start(void)
{
    int rc = ble_gap_ext_adv_start(ADV_HANDLE, 0, 0);
    if (rc && rc != BLE_HS_EALREADY) ESP_LOGE(TAG, "advertising start failed: %d", rc);
}

static int gap_cb(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "controller page %s (status %d)", ev->connect.status ? "failed to connect" : "connected",
                 ev->connect.status);
        if (ev->connect.status) adv_start();
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "controller page disconnected (reason %d)", ev->disconnect.reason);
        adv_start();   // a connectable set stops once connected
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:   // the connectable set stopped (also fires once a client connects)
        ESP_LOGI(TAG, "config advertising stopped (reason %d)", ev->adv_complete.reason);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "link encryption changed (status %d)", ev->enc_change.status);
        break;
#if CONFIG_AB_CFG_PAIRING
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io io = { 0 };
        io.action = ev->passkey.params.action;
        if (io.action == BLE_SM_IOACT_DISP) {
            io.passkey = CONFIG_AB_CFG_PASSKEY;
            ble_sm_inject_io(ev->passkey.conn_handle, &io);
            ESP_LOGI(TAG, "pairing: enter CONFIG_AB_CFG_PASSKEY on the phone");
        } else {
            ESP_LOGW(TAG, "unsupported pairing action %d", io.action);
        }
        break;
    }
#endif
    case BLE_GAP_EVENT_REPEAT_PAIRING: {   // the phone forgot the bond: replace ours
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
        break;
    }
    return 0;
}

static struct os_mbuf *mb(const uint8_t *d, size_t n)
{
    struct os_mbuf *m = os_msys_get_pkthdr(n, 0);
    if (m && os_mbuf_append(m, d, n)) {
        os_mbuf_free_chain(m);
        return NULL;
    }
    return m;
}

static esp_err_t adv_setup(void)
{
    struct ble_gap_ext_adv_params p = { 0 };
    p.connectable = 1;
    p.scannable = 1;
    p.legacy_pdu = 1;
    p.own_addr_type = BLE_OWN_ADDR_RANDOM;   // own address: see below, not the one the Auracast broadcast uses
    p.primary_phy = BLE_HCI_LE_PHY_1M;
    p.secondary_phy = BLE_HCI_LE_PHY_1M;
    p.tx_power = 127;
    p.sid = 2;
    p.itvl_min = BLE_GAP_ADV_ITVL_MS(100);
    p.itvl_max = BLE_GAP_ADV_ITVL_MS(100);
    int rc = ble_gap_ext_adv_configure(ADV_HANDLE, &p, NULL, gap_cb, NULL);
    if (rc) {
        ESP_LOGE(TAG, "adv configure: %d (is CONFIG_BT_NIMBLE_MAX_EXT_ADV_INSTANCES >= 3? delete sdkconfig)", rc);
        return ESP_FAIL;
    }
    // The Auracast broadcast already advertises from the public address. Two advertisers under one address
    // are merged into a single device by Android scanners (nRF Connect, Chrome), so the config server was
    // hidden behind "Aura". It gets its own static random address, derived from the Bluetooth MAC so it
    // stays the same across reboots (bonds keep working).
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    ble_addr_t ra = { .type = BLE_ADDR_RANDOM };
    for (int i = 0; i < 6; i++) ra.val[i] = mac[5 - i];   // NimBLE stores addresses least significant byte first
    ra.val[5] |= 0xC0;                                     // static random address: two top bits set
    if ((rc = ble_gap_ext_adv_set_addr(ADV_HANDLE, &ra))) {
        ESP_LOGE(TAG, "adv set address: %d", rc);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "config server address %02x:%02x:%02x:%02x:%02x:%02x (random), name '%s'", ra.val[5], ra.val[4],
             ra.val[3], ra.val[2], ra.val[1], ra.val[0], app_cfg_device_name());
    uint8_t ad[5 + 16] = { 2, 0x01, 0x06, 17, 0x07 };   // flags + complete list of 128-bit UUIDs
    memcpy(ad + 5, s_svc_uuid_le, 16);
    struct os_mbuf *m = mb(ad, sizeof(ad));
    if (!m || (rc = ble_gap_ext_adv_set_data(ADV_HANDLE, m))) {
        ESP_LOGE(TAG, "adv data: %d", rc);
        return ESP_FAIL;
    }
    const char *name = app_cfg_device_name();
    size_t nl = strlen(name);
    uint8_t sr[2 + CFG_NAME_MAX];
    sr[0] = (uint8_t)(nl + 1);
    sr[1] = 0x09;   // complete local name
    memcpy(sr + 2, name, nl);
    m = mb(sr, nl + 2);
    if (!m || (rc = ble_gap_ext_adv_rsp_set_data(ADV_HANDLE, m))) {
        ESP_LOGE(TAG, "scan response data: %d", rc);
        return ESP_FAIL;
    }
    return ESP_OK;
}

// ------------------------------------------------------------------ public
static bool s_gatt_ok;   // true once the config service has been handed to NimBLE

// NimBLE calls this for every service/characteristic it really puts in the GATT table
// (when the host starts). Anything missing from this log is not in the table.
static void gatt_register_cb(struct ble_gatt_register_ctxt *ctxt, void *arg)
{
    char b[BLE_UUID_STR_LEN];
    switch (ctxt->op) {
    case BLE_GATT_REGISTER_OP_SVC:
        ESP_LOGI(TAG, "GATT service %s registered, handle %d", ble_uuid_to_str(ctxt->svc.svc_def->uuid, b),
                 ctxt->svc.handle);
        break;
    case BLE_GATT_REGISTER_OP_CHR:
        ESP_LOGI(TAG, "GATT characteristic %s registered, value handle %d",
                 ble_uuid_to_str(ctxt->chr.chr_def->uuid, b), ctxt->chr.val_handle);
        break;
    default:
        break;
    }
}
esp_err_t cfg_gatt_init(void)
{
    ble_hs_cfg.gatts_register_cb = gatt_register_cb;

    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
#if CONFIG_AB_CFG_PAIRING
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;   // the phone asks for CONFIG_AB_CFG_PASSKEY
    ble_hs_cfg.sm_mitm = 1;
#else
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_mitm = 0;
    ESP_LOGW(TAG, "pairing NOT required: anyone in range can change the configuration");
#endif
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    return ESP_OK;
}

// Called by ble_host_start() right after esp_ble_audio_common_init(). The BLE Audio library adds its own
// GAP service there, and its esp_ble_audio_common_start() then commits the GATT table with ble_gatts_start(),
// which rebuilds the table from the services added since the previous start. A service added before the
// host started is therefore dropped (the phone saw only 0x1800). Ours is added in between.
esp_err_t cfg_gatt_add_services(void)
{
    int rc = ble_gatts_count_cfg(s_svcs);
    if (rc) ESP_LOGE(TAG, "ble_gatts_count_cfg failed: %d", rc);
    else if ((rc = ble_gatts_add_svcs(s_svcs))) ESP_LOGE(TAG, "ble_gatts_add_svcs failed: %d", rc);
    if (rc) {
        ESP_LOGE(TAG, "GATT services not registered: %d", rc);
        return ESP_FAIL;
    }
    s_gatt_ok = true;
    ble_svc_gap_device_name_set(app_cfg_device_name());
    ble_att_set_preferred_mtu(512);   // the audio library lowers it to 128; the page sends larger chunks
    return ESP_OK;
}

esp_err_t cfg_gatt_start(void)
{
    esp_err_t e = ble_host_start();   // idempotent; the first caller also adds our services (cfg_gatt_add_services)
    if (e != ESP_OK) return e;
    if (!s_gatt_ok) {   // do not advertise a service the board cannot serve
        ESP_LOGE(TAG, "config service was not registered (see the error above): not advertising it");
        return ESP_ERR_INVALID_STATE;
    }
    e = ble_host_audio_start();   // commits the GATT table; no-op if the Auracast bring-up already did
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "GATT table not started: %s", esp_err_to_name(e));
        return e;
    }
    e = adv_setup();
    ESP_LOGI(TAG, "config server advertising as '%s'", app_cfg_device_name());
    return ESP_OK;
}
