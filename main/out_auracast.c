// Auracast (LE Audio broadcast source) output: audio source -> LC3 -> BIS.
//
// Uses the ESP-IDF v6.1 ESP-BLE-AUDIO BAP Broadcast Source (see
// examples/bluetooth/esp_ble_audio/bap/broadcast_source). One BIG = one BAP broadcast source
// with one subgroup and one BIS (mono). The extended advertising payload comes from
// auracast_adv.c (it carries the Harman manufacturer data JBL receivers look for); the BASE
// in the periodic advertising comes from the stack itself.
#include "out_auracast.h"
#include <stdlib.h>
#include <string.h>
#include "auracast_adv.h"
#include "auracast_parse.h"
#include "ble_host.h"
#include "esp_ble_audio_bap_api.h"
#include "esp_ble_audio_codec_api.h"
#include "esp_ble_audio_common_api.h"
#include "esp_ble_audio_defs.h"
#include "esp_ble_audio_lc3_defs.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lc3_enc.h"
#include "sdkconfig.h"

static const char *TAG = "auracast";

#define MAX_BIGS CONFIG_BT_BAP_BROADCAST_SRC_COUNT
#define LTV_CODEC_FREQ 0x01
#define LTV_CODEC_DURATION 0x02
#define LTV_CODEC_CHAN_ALLOC 0x03
#define LTV_CODEC_FRAME_LEN 0x04
#define LTV_CODEC_BLKS_PER_SDU 0x05
#if defined(CONFIG_AB_AURACAST_CONTEXT_UNSPECIFIED)
#define STREAM_CONTEXT 0x0001   // Unspecified
#elif defined(CONFIG_AB_AURACAST_CONTEXT_MEDIA)
#define STREAM_CONTEXT 0x0004   // Media
#else
#define STREAM_CONTEXT 0x0005   // Media + Unspecified, what the JBL Flip 7 sends
#endif
#ifdef CONFIG_AB_AURACAST_ADV_APPEARANCE
#define ADV_APPEARANCE true
#else
#define ADV_APPEARANCE false
#endif
#ifdef CONFIG_AB_AURACAST_ADV_PBA
#define ADV_PBA true
#else
#define ADV_PBA false
#endif
#ifdef CONFIG_AB_AURACAST_ADV_DEVICE_NAME
#define ADV_DEVICE_NAME true
#else
#define ADV_DEVICE_NAME false
#endif

typedef struct {
    big_profile_t prof;
    audio_source_t *src;
    lc3_enc_t *enc;
    int reader;
    int big_idx;
    uint8_t adv_handle;

    // BAP objects. The stack keeps pointers into these, so they live as long as the BIG.
    esp_ble_audio_bap_stream_t stream;
    esp_ble_audio_bap_broadcast_source_t *source;
    esp_ble_audio_codec_cfg_t codec_cfg;
    esp_ble_audio_bap_qos_cfg_t qos;
    uint8_t cfg_data[16];
    uint8_t cfg_meta[64];
    uint8_t bis_data[8];     // BIS-specific codec config: channel allocation (optional)
    size_t bis_len;

    volatile bool streaming;   // set by the stream callbacks (BT host task)
    bool source_ready;
    bool started;
    uint16_t seq;
    uint32_t send_ok, send_fail;
    esp_err_t last_err;          // last esp_ble_audio_bap_stream_send() error in this interval
    bool first_fail_logged;
    bool len_logged;
    volatile uint32_t sent_cb;   // SDUs the controller reported as transmitted (stream .sent callback)
} big_ctx_t;

static big_ctx_t *s_bigs[BIG_MAX];
static int s_nbigs;
static int s_next_big;
static bool s_cb_registered;

// ---- parameter mapping ------------------------------------------------------
static bool freq_code(uint32_t hz, uint8_t *code)
{
    switch (hz) {
    case 16000: *code = ESP_BLE_AUDIO_CODEC_CFG_FREQ_16KHZ; return true;
    case 24000: *code = ESP_BLE_AUDIO_CODEC_CFG_FREQ_24KHZ; return true;
    case 32000: *code = ESP_BLE_AUDIO_CODEC_CFG_FREQ_32KHZ; return true;
    case 48000: *code = ESP_BLE_AUDIO_CODEC_CFG_FREQ_48KHZ; return true;
    default: return false;
    }
}

static esp_err_t build_codec_cfg(big_ctx_t *c)
{
    const big_profile_t *p = &c->prof;
    uint8_t fs;
    if (!freq_code(p->sample_rate, &fs)) return ESP_ERR_INVALID_ARG;
    uint8_t fd = p->frame_us == 7500 ? ESP_BLE_AUDIO_CODEC_CFG_DURATION_7_5
                                     : ESP_BLE_AUDIO_CODEC_CFG_DURATION_10;
    // Codec_Specific_Configuration LTVs. By default the BIS is front left (like BIS 1 of the
    // Flip 7); AB_AURACAST_CHAN_ALLOC = 0 sends none: a BIS without one is mono, which the
    // speaker plays on all its drivers.
    const uint8_t data[] = {
        2, LTV_CODEC_FREQ, fs,
        2, LTV_CODEC_DURATION, fd,
        3, LTV_CODEC_FRAME_LEN, (uint8_t)p->octets_per_frame, (uint8_t)(p->octets_per_frame >> 8),
        2, LTV_CODEC_BLKS_PER_SDU, 1,   // codec frame blocks per SDU (the Flip 7 sends it too)
    };
    memcpy(c->cfg_data, data, sizeof(data));
    c->bis_len = 0;
    if (CONFIG_AB_AURACAST_CHAN_ALLOC) {
        const uint32_t alloc = CONFIG_AB_AURACAST_CHAN_ALLOC;   // bit0 front left, bit1 front right
        const uint8_t b[] = { 5, LTV_CODEC_CHAN_ALLOC, (uint8_t)alloc, (uint8_t)(alloc >> 8),
                              (uint8_t)(alloc >> 16), (uint8_t)(alloc >> 24) };
        memcpy(c->bis_data, b, sizeof(b));
        c->bis_len = sizeof(b);
    }

    // Metadata LTVs: streaming context (Media by default), language, program info = name.
    size_t m = 0, nl = strnlen(p->name, sizeof(p->name));
    if (nl > 31) nl = 31;
    c->cfg_meta[m++] = 3; c->cfg_meta[m++] = ESP_BLE_AUDIO_METADATA_TYPE_STREAM_CONTEXT;
    c->cfg_meta[m++] = (uint8_t)STREAM_CONTEXT;
    c->cfg_meta[m++] = (uint8_t)(STREAM_CONTEXT >> 8);
    c->cfg_meta[m++] = 4; c->cfg_meta[m++] = ESP_BLE_AUDIO_METADATA_TYPE_LANG;
    memcpy(&c->cfg_meta[m], p->language, 3); m += 3;
    c->cfg_meta[m++] = (uint8_t)(nl + 1); c->cfg_meta[m++] = ESP_BLE_AUDIO_METADATA_TYPE_PROGRAM_INFO;
    memcpy(&c->cfg_meta[m], p->name, nl); m += nl;
    if (m > CONFIG_BT_AUDIO_CODEC_CFG_MAX_METADATA_SIZE) {
        ESP_LOGE(TAG, "metadata %u B exceeds BT_AUDIO_CODEC_CFG_MAX_METADATA_SIZE", (unsigned)m);
        return ESP_ERR_INVALID_SIZE;
    }

    memset(&c->codec_cfg, 0, sizeof(c->codec_cfg));
    c->codec_cfg.id = ESP_BLE_ISO_CODING_FORMAT_LC3;
    c->codec_cfg.path_id = ESP_BLE_ISO_DATA_PATH_HCI;
    c->codec_cfg.data = c->cfg_data;
    c->codec_cfg.data_len = sizeof(data);
    c->codec_cfg.meta = c->cfg_meta;
    c->codec_cfg.meta_len = m;

    uint8_t phy = p->phy == BIG_PHY_CODED ? ESP_BLE_AUDIO_BAP_QOS_CFG_CODED
                  : p->phy == BIG_PHY_1M  ? ESP_BLE_AUDIO_BAP_QOS_CFG_1M
                                          : ESP_BLE_AUDIO_BAP_QOS_CFG_2M;
    c->qos = ESP_BLE_AUDIO_BAP_QOS_CFG(p->frame_us, ESP_BLE_AUDIO_BAP_QOS_CFG_FRAMING_UNFRAMED, phy,
                                       p->octets_per_frame, p->rtn, p->max_transport_latency_ms,
                                       p->presentation_delay_us);
    return ESP_OK;
}

// ---- BAP callbacks (run in the Bluetooth host context) ----------------------
static big_ctx_t *ctx_of(const esp_ble_audio_bap_stream_t *s)
{
    for (int i = 0; i < s_nbigs; i++)
        if (&s_bigs[i]->stream == s) return s_bigs[i];
    return NULL;
}

static void stream_started_cb(esp_ble_audio_bap_stream_t *stream)
{
    big_ctx_t *c = ctx_of(stream);
    if (!c) return;
    c->seq = 0;
    c->streaming = true;
    ESP_LOGI(TAG, "'%s': ON AIR, BIS streaming (sdu %u, interval %u us)", c->prof.name,
             stream->qos ? stream->qos->sdu : 0, stream->qos ? (unsigned)stream->qos->interval : 0);
    if (stream->qos && stream->qos->sdu != c->prof.octets_per_frame)
        ESP_LOGE(TAG, "'%s': stack SDU size %u != LC3 octets per frame %u", c->prof.name,
                 (unsigned)stream->qos->sdu, (unsigned)c->prof.octets_per_frame);
}

static void stream_stopped_cb(esp_ble_audio_bap_stream_t *stream, uint8_t reason)
{
    big_ctx_t *c = ctx_of(stream);
    if (!c) return;
    c->streaming = false;
    ESP_LOGW(TAG, "'%s': BIS stopped, reason 0x%02x", c->prof.name, reason);
}

static void stream_disconnected_cb(esp_ble_audio_bap_stream_t *stream, uint8_t reason)
{
    big_ctx_t *c = ctx_of(stream);
    if (!c) return;
    c->streaming = false;
    ESP_LOGW(TAG, "'%s': ISO disconnected, reason 0x%02x", c->prof.name, reason);
}

// Endpoint state of the BIS as the stack sees it (4 = streaming), -1 if unknown.
static int ep_state(big_ctx_t *c)
{
    esp_ble_audio_bap_ep_info_t info = { 0 };
    if (!c->stream.ep || esp_ble_audio_bap_ep_get_info(c->stream.ep, &info)) return -1;
    return (int)info.state;
}

// The controller finished transmitting an SDU (same callback the IDF example paces itself with).
static void stream_sent_cb(esp_ble_audio_bap_stream_t *stream, void *user_data)
{
    big_ctx_t *c = ctx_of(stream);
    if (c) c->sent_cb++;
}

static esp_ble_audio_bap_stream_ops_t s_stream_ops = {
    .started = stream_started_cb,
    .sent = stream_sent_cb,
    .stopped = stream_stopped_cb,
    .disconnected = stream_disconnected_cb,
};

static void source_started_cb(esp_ble_audio_bap_broadcast_source_t *source)
{
    ESP_LOGI(TAG, "broadcast source started");
}

static void source_stopped_cb(esp_ble_audio_bap_broadcast_source_t *source, uint8_t reason)
{
    ESP_LOGW(TAG, "broadcast source stopped, reason 0x%02x", reason);
}

static esp_ble_audio_bap_broadcast_source_cb_t s_source_cb = {
    .started = source_started_cb,
    .stopped = source_stopped_cb,
};

// ---- BLE backend --------------------------------------------------------------
// Phase 1: create the BAP broadcast source (no radio activity yet).
static esp_err_t backend_create(big_ctx_t *c)
{
    esp_err_t e = ble_host_start();
    if (e != ESP_OK) return e;

    if (!s_cb_registered) {
        e = esp_ble_audio_bap_broadcast_source_register_cb(&s_source_cb);
        if (e != ESP_OK) return e;
        s_cb_registered = true;
    }
    if ((e = build_codec_cfg(c)) != ESP_OK) return e;

    esp_ble_audio_bap_broadcast_source_stream_param_t sp = {
        .stream = &c->stream,
        .data = c->bis_len ? c->bis_data : NULL,
        .data_len = c->bis_len,
    };
    esp_ble_audio_bap_broadcast_source_subgroup_param_t gp = {
        .params_count = 1, .params = &sp, .codec_cfg = &c->codec_cfg,
    };
    esp_ble_audio_bap_broadcast_source_param_t cp = {
        .params_count = 1, .params = &gp, .qos = &c->qos,
        .packing = ESP_BLE_ISO_PACKING_SEQUENTIAL,
        .encryption = c->prof.encrypted,
    };
    if (c->prof.encrypted) {
        size_t n = strnlen(c->prof.code, 16);
        if (n == 0) return ESP_ERR_INVALID_ARG;
        memcpy(cp.broadcast_code, c->prof.code, n);   // zero-padded: struct is zero-initialised
    }
    esp_ble_audio_bap_stream_cb_register(&c->stream, &s_stream_ops);
    e = esp_ble_audio_bap_broadcast_source_create(&cp, &c->source);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "'%s': broadcast_source_create: %s", c->prof.name, esp_err_to_name(e));
        return e;
    }
    c->source_ready = true;
    return ESP_OK;
}

static void log_emit(void *ctx, const char *line) { ESP_LOGI(TAG, "    %s", line); }

// Phase 2: advertising (extended + periodic with the BASE), then start the BIG.
static esp_err_t backend_go(big_ctx_t *c)
{
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_BT);
    // Broadcast_ID: per-profile value, else the fixed Kconfig one (+ BIG index so two BIGs differ),
    // else derived from the Bluetooth MAC.
    uint32_t id = c->prof.broadcast_id ? c->prof.broadcast_id
                  : CONFIG_AB_AURACAST_BROADCAST_ID
                      ? ((CONFIG_AB_AURACAST_BROADCAST_ID + (uint32_t)c->big_idx) & 0xFFFFFF)
                      : auracast_broadcast_id(mac, (uint8_t)c->big_idx);
    // Optional hex overrides copied from a real JBL source (see the scanner, auracast_scan.c).
    uint8_t mfg[64], extra[96];
    int mfg_n = auracast_hex_decode(CONFIG_AB_AURACAST_JBL_MFG_HEX, mfg, sizeof(mfg));
    int extra_n = auracast_hex_decode(CONFIG_AB_AURACAST_EXTRA_AD_HEX, extra, sizeof(extra));
    uint8_t per_extra[48];
    int pextra_n = auracast_hex_decode(CONFIG_AB_AURACAST_PER_EXTRA_AD_HEX, per_extra, sizeof(per_extra));
    if (mfg_n < 0 || extra_n < 0 || pextra_n < 0) {
        ESP_LOGE(TAG, "'%s': AB_AURACAST_JBL_MFG_HEX / EXTRA_AD_HEX / PER_EXTRA_AD_HEX is not valid hex "
                      "(or too long)", c->prof.name);
        return ESP_ERR_INVALID_ARG;
    }
    const auracast_adv_cfg_t ac = {
        .jbl_compat = c->prof.jbl_compat,
        .company_id = CONFIG_AB_AURACAST_JBL_COMPANY_ID,
        .zero_bytes = CONFIG_AB_AURACAST_JBL_ZERO_BYTES,
        .tail = CONFIG_AB_AURACAST_JBL_TAG,
        .appearance = ADV_APPEARANCE,
        .mfg = mfg_n > 0 ? mfg : NULL,
        .mfg_len = (size_t)mfg_n,
        .extra = extra_n > 0 ? extra : NULL,
        .extra_len = (size_t)extra_n,
        .omit_pba = !ADV_PBA,
        .device_name = ADV_DEVICE_NAME,
    };
    uint8_t adv[255];
    size_t adv_n = auracast_build_ext_adv(&c->prof, id, &ac, adv, sizeof(adv));
    if (!adv_n) {
        ESP_LOGE(TAG, "'%s': cannot build extended advertising data", c->prof.name);
        return ESP_ERR_INVALID_ARG;
    }

    // BASE from the stack: [0]=AD len, [1]=0x16, then UUID 0x1851 + BASE (see the IDF example).
    NET_BUF_SIMPLE_DEFINE(base_buf, 160);
    esp_err_t e = esp_ble_audio_bap_broadcast_source_get_base(c->source, &base_buf);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "'%s': get_base: %s", c->prof.name, esp_err_to_name(e));
        return e;
    }
    uint8_t per[200];
    if (base_buf.len + 2 > sizeof(per)) return ESP_ERR_INVALID_SIZE;
    per[0] = (uint8_t)(1 + base_buf.len);
    per[1] = 0x16;   // service data, 16-bit UUID
    memcpy(&per[2], base_buf.data, base_buf.len);
    size_t per_n = 2 + base_buf.len;
    // What the Flip 7 sends after the BASE: one more AD structure in the periodic data, copied
    // verbatim (AB_AURACAST_PER_EXTRA_AD_HEX).
    if (pextra_n > 0) {
        size_t i = 0;
        while (i < (size_t)pextra_n) {   // must be well-formed AD structures
            size_t l = per_extra[i];
            if (l == 0 || i + 1 + l > (size_t)pextra_n) {
                ESP_LOGE(TAG, "'%s': AB_AURACAST_PER_EXTRA_AD_HEX is not a well-formed AD sequence",
                         c->prof.name);
                return ESP_ERR_INVALID_ARG;
            }
            i += 1 + l;
        }
        if (per_n + (size_t)pextra_n > sizeof(per)) return ESP_ERR_INVALID_SIZE;
        memcpy(&per[per_n], per_extra, (size_t)pextra_n);
        per_n += (size_t)pextra_n;
    }

    // Cross-check against our own BASE builder (useful when a receiver does not like it).
    uint8_t own[255];
    size_t own_n = auracast_build_base(&c->prof, own, sizeof(own), STREAM_CONTEXT);
    ESP_LOGI(TAG, "'%s': broadcast id 0x%06x, ext adv %u B, BASE %u B (own builder: %u B)",
             c->prof.name, (unsigned)id, (unsigned)adv_n, (unsigned)per_n, (unsigned)own_n);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, adv, adv_n, ESP_LOG_INFO);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, per, per_n, ESP_LOG_INFO);
    // Same decoding as the scanner prints for a real source, so both can be compared line by line.
    ESP_LOGI(TAG, "'%s': what we advertise (extended advertising):", c->prof.name);
    auracast_describe_ext_adv(adv, adv_n, log_emit, NULL);
    ESP_LOGI(TAG, "'%s': what we advertise (periodic advertising, BASE from the stack):", c->prof.name);
    auracast_describe_base(per, per_n, log_emit, NULL);
    if (pextra_n > 0) {
        ESP_LOGI(TAG, "'%s': periodic advertising also carries, after the BASE (copied from the Flip 7):",
                 c->prof.name);
        auracast_describe_ext_adv(per_extra, (size_t)pextra_n, log_emit, NULL);
    }

    e = ble_host_adv_start(c->adv_handle, (uint8_t)c->big_idx, adv, adv_n, per, per_n,
                           c->prof.tx_power_dbm);
    if (e != ESP_OK) return e;

    esp_ble_audio_bap_broadcast_adv_info_t info = { .adv_handle = c->adv_handle };
    if ((e = esp_ble_audio_bap_broadcast_adv_add(&info)) != ESP_OK) {
        ESP_LOGE(TAG, "'%s': broadcast_adv_add: %s", c->prof.name, esp_err_to_name(e));
        return e;
    }
    if ((e = esp_ble_audio_bap_broadcast_source_start(c->source, c->adv_handle)) != ESP_OK) {
        ESP_LOGE(TAG, "'%s': broadcast_source_start: %s", c->prof.name, esp_err_to_name(e));
        return e;
    }
    // Advertising is running and the BIG start was accepted, but the BIG is only really on air once
    // stream_started_cb logs "BIS streaming".
    ESP_LOGI(TAG, "'%s': BIG start requested (adv set %u, %u Hz, %u us frames, %u B/frame, rtn %u); "
                  "on air only when 'BIS streaming' follows",
             c->prof.name, c->adv_handle, (unsigned)c->prof.sample_rate, (unsigned)c->prof.frame_us,
             (unsigned)c->prof.octets_per_frame, (unsigned)c->prof.rtn);
    return ESP_OK;
}

static esp_err_t backend_send(big_ctx_t *c, const uint8_t *sdu, size_t len)
{
    esp_err_t e = esp_ble_audio_bap_stream_send(&c->stream, sdu, (uint16_t)len, c->seq);
    if (e != ESP_OK) {
        c->last_err = e;
        if (!c->first_fail_logged) {   // once per BIG: the first failure is the informative one
            c->first_fail_logged = true;
            ESP_LOGW(TAG, "'%s': first stream_send failure: %s (0x%x), seq %u, len %u, "
                          "free heap %u (internal %u)",
                     c->prof.name, esp_err_to_name(e), (unsigned)e, (unsigned)c->seq,
                     (unsigned)len, (unsigned)esp_get_free_heap_size(),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        }
    } else if (c->first_fail_logged && c->send_ok == 0) {
        ESP_LOGI(TAG, "'%s': first successful stream_send at seq %u", c->prof.name,
                 (unsigned)c->seq);
    }
    c->seq++;
    return e;
}

// ---- Encoder task -----------------------------------------------------------
static void big_task(void *arg)
{
    big_ctx_t *c = arg;
    const size_t n = lc3_enc_frame_samples(c->enc);
    const size_t expect_n = (size_t)((uint64_t)c->prof.sample_rate * c->prof.frame_us / 1000000u);
    if (n != expect_n)
        ESP_LOGE(TAG, "'%s': LC3 encoder wants %u samples/frame but %u Hz x %u us = %u",
                 c->prof.name, (unsigned)n, (unsigned)c->prof.sample_rate,
                 (unsigned)c->prof.frame_us, (unsigned)expect_n);
    else
        ESP_LOGI(TAG, "'%s': encoder frame = %u samples", c->prof.name, (unsigned)n);
    int16_t *pcm = malloc(n * sizeof(int16_t));
    uint8_t *sdu = malloc(c->prof.octets_per_frame);
    if (!pcm || !sdu) {
        ESP_LOGE(TAG, "no memory");
        vTaskDelete(NULL);
    }
#ifdef CONFIG_AB_AURACAST_DRY_RUN
    const bool dry = !c->source_ready;
#else
    const bool dry = false;
#endif

    uint32_t frames = 0, errors = 0, paced = 0, starved = 0;
    int64_t enc_us_sum = 0, enc_us_max = 0, t_log = esp_timer_get_time();
    // Send schedule: the BIG carries exactly one SDU per frame_us. Anything faster only piles up
    // in the controller queue (IsoFlowCtrl[queued=...] growing, then IsoTxNowNoMem).
    int64_t next_due = 0;
    int64_t t_rate = esp_timer_get_time();
    uint64_t smp_last = (uint64_t)c->src->samples_in;
    for (;;) {
        // The capture ring paces this loop (one frame of PCM every frame_us).
        size_t have = 0;
        while (have < n) {
            size_t g = audio_source_read(c->src, c->reader, pcm + have, n - have, 100);
            have += g;
            if (g) {
                starved = 0;
            } else if (++starved % 50 == 10) {   // after 1 s, then every 5 s
                ESP_LOGE(TAG, "'%s': audio source '%s' delivered NO audio for %u s, so nothing can be "
                              "sent (did the capture driver start? see the audio_in log)",
                         c->prof.name, c->src->name, (unsigned)(starved / 10));
            }
        }
        if (!c->streaming && !dry) {
            next_due = 0;
            // Nobody to send to yet: drop the audio, but say what we are waiting for.
            if (esp_timer_get_time() - t_log >= 5000000) {
                if (c->source_ready)
                    ESP_LOGW(TAG, "'%s': BIS is not streaming yet (stack endpoint state %d, 4 = streaming): "
                                  "nothing is going out. A speaker that is not listening does NOT cause "
                                  "this, a broadcast streams without receivers",
                             c->prof.name, ep_state(c));
                else
                    ESP_LOGI(TAG, "'%s': BLE source not running (see earlier errors)", c->prof.name);
                t_log = esp_timer_get_time();
            }
            continue;
        }

        if (!dry) {
            // Never submit more than one SDU per frame_us (half a frame of jitter allowed).
            int64_t now = esp_timer_get_time();
            const int64_t fu = c->prof.frame_us;
            if (next_due == 0 || now > next_due + 4 * fu) next_due = now;   // start / after a stall
            if (now < next_due - fu / 2) {
                paced++;
                continue;
            }
            next_due += fu;
        }

        size_t len = 0;
        int64_t t0 = esp_timer_get_time();
        esp_err_t e = lc3_enc_encode(c->enc, pcm, sdu, c->prof.octets_per_frame, &len);
        int64_t dt = esp_timer_get_time() - t0;
        if (e != ESP_OK) {
            errors++;
            continue;
        }
        if (len != c->prof.octets_per_frame) {
            // The BASE promises octets_per_frame per SDU: a different size would be garbage for the
            // speaker's decoder, so it is dropped instead of sent.
            errors++;
            if (!c->len_logged) {
                c->len_logged = true;
                ESP_LOGE(TAG, "'%s': LC3 encoder produced %u B but the BASE says %u B per frame, "
                              "dropping these frames (check the encoder bitrate/nbyte config)",
                         c->prof.name, (unsigned)len, (unsigned)c->prof.octets_per_frame);
            }
            continue;
        }
        frames++;
        enc_us_sum += dt;
        if (dt > enc_us_max) enc_us_max = dt;
        if (!dry) {
            if (backend_send(c, sdu, len) == ESP_OK) c->send_ok++;
            else c->send_fail++;
        }

        if (esp_timer_get_time() - t_log >= 5000000) {
            ESP_LOGI(TAG, "'%s': %u frames, %u enc errors, sent %u / dropped %u, encode avg %u us / "
                          "max %u us (budget %u us)",
                     c->prof.name, (unsigned)frames, (unsigned)errors, (unsigned)c->send_ok,
                     (unsigned)c->send_fail, (unsigned)(frames ? enc_us_sum / frames : 0),
                     (unsigned)enc_us_max, (unsigned)c->prof.frame_us);
            if (c->send_fail)
                ESP_LOGW(TAG, "'%s': %u sends failed, last error %s (0x%x); free heap %u (internal %u)",
                         c->prof.name, (unsigned)c->send_fail, esp_err_to_name(c->last_err),
                         (unsigned)c->last_err, (unsigned)esp_get_free_heap_size(),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
            {
                uint32_t cb = c->sent_cb;
                c->sent_cb = 0;
                ESP_LOGI(TAG, "'%s': controller reported %u SDU(s) transmitted (BIS state %d, 4 = streaming)",
                         c->prof.name, (unsigned)cb, ep_state(c));
                if (c->send_ok && !cb)
                    ESP_LOGW(TAG, "'%s': stream_send accepted %u SDUs but the controller reported none "
                                  "as transmitted: nothing is probably going out",
                             c->prof.name, (unsigned)c->send_ok);
            }
            {
                int64_t tn = esp_timer_get_time();
                uint64_t smp = (uint64_t)c->src->samples_in;
                unsigned hz = tn > t_rate
                                  ? (unsigned)((smp - smp_last) * 1000000ULL / (uint64_t)(tn - t_rate))
                                  : 0;
                ESP_LOGI(TAG, "'%s': capture delivers %u samples/s (BIG expects %u), "
                              "pacing skipped %u frames",
                         c->prof.name, hz, (unsigned)c->prof.sample_rate, (unsigned)paced);
                if (hz > c->prof.sample_rate + c->prof.sample_rate / 10)
                    ESP_LOGE(TAG, "capture runs faster than real time (%u vs %u Hz): check the I2S/"
                                  "codec rate and slot setup; frames are skipped to keep the BIG "
                                  "queue bounded, so the audio will be wrong",
                             hz, (unsigned)c->prof.sample_rate);
                smp_last = smp;
                t_rate = tn;
                paced = 0;
            }
            frames = errors = 0;
            c->last_err = ESP_OK;
            c->send_ok = c->send_fail = 0;
            enc_us_sum = enc_us_max = 0;
            t_log = esp_timer_get_time();
        }
    }
}

int out_auracast_max_bigs(void) { return MAX_BIGS; }

esp_err_t out_auracast_start(const big_profile_t *profile, audio_source_t *src)
{
    if (!profile || !src) return ESP_ERR_INVALID_ARG;
    if (s_nbigs >= MAX_BIGS || s_nbigs >= BIG_MAX) {
        ESP_LOGE(TAG, "no more BIGs: the Bluetooth stack was built for %d", MAX_BIGS);
        return ESP_ERR_NO_MEM;
    }
    if (src->sample_rate != profile->sample_rate) {
        ESP_LOGE(TAG, "source is %u Hz but BIG needs %u Hz (no resampler yet)",
                 (unsigned)src->sample_rate, (unsigned)profile->sample_rate);
        return ESP_ERR_INVALID_ARG;
    }
    big_ctx_t *c = calloc(1, sizeof(*c));
    if (!c) return ESP_ERR_NO_MEM;
    c->prof = *profile;
    c->src = src;
    c->big_idx = s_next_big++;
    c->adv_handle = (uint8_t)c->big_idx;

    lc3_enc_cfg_t ec = {
        .sample_rate = profile->sample_rate,
        .frame_us = profile->frame_us,
        .octets_per_frame = profile->octets_per_frame,
    };
    esp_err_t e = lc3_enc_create(&ec, &c->enc);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "LC3 encoder unavailable: %s (set AB_LC3_BACKEND)", esp_err_to_name(e));
        free(c);
        return e;
    }
    c->reader = audio_source_add_reader(src, 100);
    if (c->reader < 0) {
        lc3_enc_destroy(c->enc);
        free(c);
        return ESP_ERR_NO_MEM;
    }
    e = backend_create(c);
    if (e != ESP_OK) {
#ifdef CONFIG_AB_AURACAST_DRY_RUN
        ESP_LOGW(TAG, "'%s': BLE unavailable (%s), dry run", c->prof.name, esp_err_to_name(e));
#else
        ESP_LOGE(TAG, "'%s': BLE setup failed: %s", c->prof.name, esp_err_to_name(e));
        lc3_enc_destroy(c->enc);
        free(c);
        return e;
#endif
    }
    s_bigs[s_nbigs++] = c;
    return ESP_OK;
}

esp_err_t out_auracast_go(void)
{
    if (s_nbigs == 0) return ESP_ERR_INVALID_STATE;

    esp_err_t e = esp_ble_audio_common_start(NULL);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "esp_ble_audio_common_start: %s", esp_err_to_name(e));
#ifndef CONFIG_AB_AURACAST_DRY_RUN
        return e;
#endif
    }

    int live = 0;
    for (int i = 0; i < s_nbigs; i++) {
        big_ctx_t *c = s_bigs[i];
        if (c->started) continue;
        if (c->source_ready && e == ESP_OK) {
            esp_err_t b = backend_go(c);
            if (b != ESP_OK) {
                ESP_LOGE(TAG, "'%s': start failed: %s", c->prof.name, esp_err_to_name(b));
                c->source_ready = false;
#ifndef CONFIG_AB_AURACAST_DRY_RUN
                continue;
#endif
            }
        }
        // The LC3 encoder may use SIMD routines, which only exist on core 1 of the S31.
        if (xTaskCreatePinnedToCore(big_task, "big", 6144, c, 9, NULL, CONFIG_AB_LC3_CORE) != pdPASS)
            return ESP_ERR_NO_MEM;
        c->started = true;
        live++;
    }
    ESP_LOGI(TAG, "%d BIG(s) running (BLE %s)", live,
             e == ESP_OK ? "audio layer started" : "NOT started, dry run");
    return live ? ESP_OK : ESP_FAIL;
}
