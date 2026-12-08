#include "usb_out.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio_in.h"
#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "usb/uac_host.h"
#include "usb/usb_host.h"

static const char *TAG = "usb_out";

#define TONE_SOURCE_NAME "tone-440"   // name given in src_tone.c

typedef struct {
    uint8_t addr;
    uint8_t iface;
} conn_evt_t;

typedef struct {
    uint8_t channels;
    uint8_t bits;       // bit resolution announced by the device
    uint8_t subframe;   // bytes per sample on the wire (2, 3 or 4)
    uint32_t rate;
} fmt_t;

static audio_source_t *s_src;
static int s_reader = -1;
static QueueHandle_t s_conn_q;
static volatile bool s_gone;   // set by the device callback when the speaker is unplugged
static int16_t *s_pcm;         // one chunk of mono samples
static uint8_t *s_raw;         // the same chunk packed for USB
static size_t s_chunk;         // samples per chunk

// ---------------------------------------------------------------------------------------------
// Audio plumbing
// ---------------------------------------------------------------------------------------------
static audio_source_t *pick_source(void)
{
#if CONFIG_AB_USB_PREFER_TONE
    for (int i = 0; i < audio_in_count(); i++) {
        audio_source_t *s = audio_in_get(i);
        if (s && s->name && strcmp(s->name, TONE_SOURCE_NAME) == 0) return s;
    }
#endif
    return audio_in_get(0);
}

// Our reader keeps receiving audio even when no speaker is plugged in. Draining it keeps the
// shared 'overruns' counter of the source meaningful for the other consumers.
static void drain(void)
{
    while (audio_source_read(s_src, s_reader, s_pcm, s_chunk, 0) > 0) {}
}

// Mono int16 -> USB frames: the same sample on every channel, left-justified in the subframe.
static size_t pack(const int16_t *in, size_t n, const fmt_t *f, uint8_t *out)
{
    uint8_t *p = out;
    for (size_t i = 0; i < n; i++) {
        uint16_t u = (uint16_t)in[i];
        uint8_t lo = (uint8_t)(u & 0xff), hi = (uint8_t)(u >> 8);
        for (int c = 0; c < f->channels; c++) {
            if (f->subframe == 2) {
                *p++ = lo;
                *p++ = hi;
            } else if (f->subframe == 3) {
                *p++ = 0;
                *p++ = lo;
                *p++ = hi;
            } else {
                *p++ = 0;
                *p++ = 0;
                *p++ = lo;
                *p++ = hi;
            }
        }
    }
    return (size_t)(p - out);
}

// ---------------------------------------------------------------------------------------------
// Format negotiation
// ---------------------------------------------------------------------------------------------
static bool alt_has_rate(const uac_host_dev_alt_param_t *a, uint32_t rate)
{
    if (a->sample_freq_type == 0) return rate >= a->sample_freq_lower && rate <= a->sample_freq_upper;
    int n = a->sample_freq_type < UAC_FREQ_NUM_MAX ? a->sample_freq_type : UAC_FREQ_NUM_MAX;
    for (int i = 0; i < n; i++) {
        if (a->sample_freq[i] == rate) return true;
    }
    return false;
}

// Logs every alternate setting (this is what tells us what the Flip 7 accepts) and picks the best
// one that can carry our sample rate: wanted channel count first, then 16-bit.
static bool pick_format(uac_host_device_handle_t h, uint32_t rate, fmt_t *out)
{
    uac_host_dev_info_t info;
    if (uac_host_get_device_info(h, &info) != ESP_OK) return false;
    int best = -1;
    for (uint8_t alt = 1; alt <= info.iface_alt_num; alt++) {
        uac_host_dev_alt_param_t a;
        if (uac_host_get_device_alt_param(h, alt, &a) != ESP_OK) continue;
        char rates[48];
        if (a.sample_freq_type == 0) {
            snprintf(rates, sizeof(rates), "%u-%u Hz", (unsigned)a.sample_freq_lower, (unsigned)a.sample_freq_upper);
        } else {
            snprintf(rates, sizeof(rates), "%u rate(s), first %u Hz", (unsigned)a.sample_freq_type,
                     (unsigned)a.sample_freq[0]);
        }
        ESP_LOGI(TAG, "alt %u: fmt %u, %u ch, %u bit in %u B, %s", (unsigned)alt, (unsigned)a.format,
                 (unsigned)a.channels, (unsigned)a.bit_resolution, (unsigned)a.subframe_size, rates);
        if (a.format != 1) continue;   // PCM only
        if (a.channels < 1 || a.channels > 2) continue;
        if (a.subframe_size < 2 || a.subframe_size > 4) continue;
        if (!alt_has_rate(&a, rate)) continue;
        int score = (a.channels == CONFIG_AB_USB_CHANNELS ? 100 : 50) + (a.subframe_size == 2 ? 10 : 0);
        if (score > best) {
            best = score;
            out->channels = a.channels;
            out->bits = a.bit_resolution;
            out->subframe = a.subframe_size;
            out->rate = rate;
        }
    }
    return best >= 0;
}

// ---------------------------------------------------------------------------------------------
// Callbacks
// ---------------------------------------------------------------------------------------------
static void driver_cb(uint8_t addr, uint8_t iface, const uac_host_driver_event_t ev, void *arg)
{
    (void)arg;
    if (ev == UAC_HOST_DRIVER_EVENT_TX_CONNECTED) {
        conn_evt_t e = { .addr = addr, .iface = iface };
        xQueueSend(s_conn_q, &e, 0);
    } else {
        ESP_LOGI(TAG, "audio input interface %u/%u ignored (we only play)", (unsigned)addr, (unsigned)iface);
    }
}

static void device_cb(uac_host_device_handle_t h, const uac_host_device_event_t ev, void *arg)
{
    (void)h;
    (void)arg;
    switch (ev) {
    case UAC_HOST_DRIVER_EVENT_DISCONNECTED:
        s_gone = true;
        break;
    case UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "USB transfer error");
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------------------------
// Streaming
// ---------------------------------------------------------------------------------------------
static void stream_loop(uac_host_device_handle_t h, const fmt_t *f)
{
    uint32_t sent_ms = 0, werr = 0;
    TickType_t t_log = xTaskGetTickCount();
    // Start from the freshest audio: whatever queued before the speaker was ready is stale.
    drain();
    while (!s_gone) {
        size_t n = audio_source_read(s_src, s_reader, s_pcm, s_chunk, 20);
        if (n == 0) continue;
        size_t bytes = pack(s_pcm, n, f, s_raw);
        // The UAC driver copies into its own ring and sends asynchronously. If that ring is full
        // (clock drift between capture and USB) the write times out and this chunk is dropped,
        // which bounds the latency instead of letting it grow.
        if (uac_host_device_write(h, s_raw, (uint32_t)bytes, pdMS_TO_TICKS(50)) == ESP_OK) {
            sent_ms += (uint32_t)(n * 1000 / f->rate);
        } else {
            werr++;
        }
        if (xTaskGetTickCount() - t_log >= pdMS_TO_TICKS(5000)) {
            t_log = xTaskGetTickCount();
            ESP_LOGI(TAG, "usb: %u ms sent, %u dropped writes", (unsigned)sent_ms, (unsigned)werr);
        }
    }
}

static void run_device(const conn_evt_t *e)
{
    s_gone = false;
    ESP_LOGI(TAG, "USB audio output found (addr %u, iface %u)", (unsigned)e->addr, (unsigned)e->iface);

    // Size of the driver ring, in ms of 16-bit stereo at the source rate. It bounds the worst-case
    // latency; 24/32-bit formats hold proportionally fewer ms.
    uint32_t bytes_per_ms = (s_src->sample_rate / 1000) * 2 * 2;
    uac_host_device_config_t dc = {
        .addr = e->addr,
        .iface_num = e->iface,
        .buffer_size = bytes_per_ms * CONFIG_AB_USB_BUFFER_MS,
        .buffer_threshold = bytes_per_ms * CONFIG_AB_USB_BUFFER_MS / 2,
        .callback = device_cb,
        .callback_arg = NULL,
    };
    uac_host_device_handle_t h = NULL;
    esp_err_t r = uac_host_device_open(&dc, &h);
    if (r != ESP_OK) {
        ESP_LOGE(TAG, "open failed: %s", esp_err_to_name(r));
        return;
    }
    uac_host_printf_device_param(h);

    fmt_t f = { 0 };
    if (!pick_format(h, s_src->sample_rate, &f)) {
        ESP_LOGE(TAG, "the speaker offers no PCM alt setting at %u Hz (see 'alt' lines above); "
                      "resampling (hardware ASRC) is still a TODO", (unsigned)s_src->sample_rate);
        uac_host_device_close(h);
        return;
    }
    uac_host_stream_config_t sc = {
        .channels = f.channels,
        .bit_resolution = f.bits,
        .sample_freq = f.rate,
    };
    r = uac_host_device_start(h, &sc);
    if (r != ESP_OK) {
        ESP_LOGE(TAG, "start failed: %s", esp_err_to_name(r));
        uac_host_device_close(h);
        return;
    }
    // Best effort: many speakers have no USB volume/mute control.
    uac_host_device_set_mute(h, false);
    uac_host_device_set_volume(h, CONFIG_AB_USB_VOLUME);

    ESP_LOGI(TAG, "streaming to USB: %u Hz, %u ch, %u bit (%u B/sample), source '%s'", (unsigned)f.rate,
             (unsigned)f.channels, (unsigned)f.bits, (unsigned)f.subframe, s_src->name);
    stream_loop(h, &f);

    if (!s_gone) uac_host_device_stop(h);
    uac_host_device_close(h);
    ESP_LOGW(TAG, "USB audio output closed, waiting for a speaker");
}

static void usb_out_task(void *arg)
{
    (void)arg;
    for (;;) {
        conn_evt_t e;
        if (xQueueReceive(s_conn_q, &e, pdMS_TO_TICKS(10)) == pdTRUE) {
            run_device(&e);
        } else {
            drain();
        }
    }
}

static void usb_lib_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}

// ---------------------------------------------------------------------------------------------
// Probe: says what is plugged in, even when it is not a UAC 1.0 device (usb_host_uac stays silent
// then, and "nothing happens" is hard to debug).
// ---------------------------------------------------------------------------------------------
#if CONFIG_AB_USB_PROBE
static usb_host_client_handle_t s_probe;
static QueueHandle_t s_probe_q;

static void probe_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        uint8_t addr = msg->new_dev.address;
        xQueueSend(s_probe_q, &addr, 0);
    }
}

static void probe_device(uint8_t addr)
{
    usb_device_handle_t dev;
    if (usb_host_device_open(s_probe, addr, &dev) != ESP_OK) return;
    const usb_device_desc_t *dd;
    if (usb_host_get_device_descriptor(dev, &dd) == ESP_OK) {
        ESP_LOGI(TAG, "probe: USB device @%u VID %04x PID %04x, device class 0x%02x", (unsigned)addr,
                 (unsigned)dd->idVendor, (unsigned)dd->idProduct, (unsigned)dd->bDeviceClass);
    }
    const usb_config_desc_t *cd;
    if (usb_host_get_active_config_descriptor(dev, &cd) == ESP_OK) {
        const uint8_t *p = (const uint8_t *)cd;
        size_t total = cd->wTotalLength, off = 0;
        bool uac1 = false, uac2 = false;
        while (off + 2 <= total && p[off] >= 2) {
            // Interface descriptor: bLength 9, type 4; class at +5, subclass +6, protocol +7.
            if (p[off + 1] == 4 && p[off] >= 9 && p[off + 5] == 0x01) {
                uint8_t sub = p[off + 6], proto = p[off + 7];
                ESP_LOGI(TAG, "probe:   audio interface %u alt %u: subclass %u (1=control, 2=streaming), protocol 0x%02x",
                         (unsigned)p[off + 2], (unsigned)p[off + 3], (unsigned)sub, (unsigned)proto);
                if (proto == 0x20) uac2 = true;
                else uac1 = true;
            }
            off += p[off];
        }
        if (uac2 && !uac1) {
            ESP_LOGW(TAG, "probe: this is a UAC 2.0 device; usb_host_uac only supports UAC 1.0, so no "
                          "audio output will start for it");
        } else if (!uac1 && !uac2) {
            ESP_LOGW(TAG, "probe: no audio interface found in the active configuration");
        }
    }
    usb_host_device_close(s_probe, dev);
}

static void probe_task(void *arg)
{
    (void)arg;
    usb_host_client_config_t cc = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = { .client_event_callback = probe_event_cb, .callback_arg = NULL },
    };
    if (usb_host_client_register(&cc, &s_probe) != ESP_OK) {
        ESP_LOGW(TAG, "probe client not registered");
        vTaskDelete(NULL);
    }
    for (;;) {
        usb_host_client_handle_events(s_probe, portMAX_DELAY);
        uint8_t addr;
        while (xQueueReceive(s_probe_q, &addr, 0) == pdTRUE) probe_device(addr);
    }
}
#endif

// ---------------------------------------------------------------------------------------------
esp_err_t usb_out_start(void)
{
    s_src = pick_source();
    if (!s_src) return ESP_ERR_NOT_FOUND;

    s_chunk = (size_t)(s_src->sample_rate / 1000) * CONFIG_AB_USB_CHUNK_MS;
    s_pcm = malloc(s_chunk * sizeof(int16_t));
    s_raw = malloc(s_chunk * 2 * 4);   // worst case: stereo, 4 bytes per sample
    s_conn_q = xQueueCreate(4, sizeof(conn_evt_t));
#if CONFIG_AB_USB_PROBE
    s_probe_q = xQueueCreate(4, sizeof(uint8_t));
    if (!s_probe_q) return ESP_ERR_NO_MEM;
#endif
    if (!s_pcm || !s_raw || !s_conn_q) return ESP_ERR_NO_MEM;

    s_reader = audio_source_add_reader(s_src, CONFIG_AB_USB_RING_MS);
    if (s_reader < 0) return ESP_ERR_NO_MEM;

#if CONFIG_AB_USB_VBUS_GPIO >= 0
    // Some boards switch the 5 V of the USB-A port with a GPIO.
    gpio_config_t g = {
        .pin_bit_mask = 1ULL << CONFIG_AB_USB_VBUS_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&g);
    gpio_set_level(CONFIG_AB_USB_VBUS_GPIO, CONFIG_AB_USB_VBUS_ACTIVE_HIGH ? 1 : 0);
#endif

    usb_host_config_t hc = {
        .skip_phy_setup = false,
        .root_port_unpowered = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    esp_err_t e = usb_host_install(&hc);
    if (e != ESP_OK) return e;
    xTaskCreatePinnedToCore(usb_lib_task, "usb_lib", 4096, NULL, 7, NULL, 0);

    uac_host_driver_config_t uc = {
        .create_background_task = true,
        .task_priority = 6,
        .stack_size = 4096,
        .core_id = 0,
        .callback = driver_cb,
        .callback_arg = NULL,
    };
    e = uac_host_install(&uc);
    if (e != ESP_OK) return e;

#if CONFIG_AB_USB_PROBE
    xTaskCreatePinnedToCore(probe_task, "usb_probe", 4096, NULL, 4, NULL, 0);
#endif
    if (xTaskCreatePinnedToCore(usb_out_task, "usb_out", 6144, NULL, 5, NULL, 0) != pdPASS) return ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "USB host up, waiting for a USB speaker (source '%s', %u Hz)", s_src->name,
             (unsigned)s_src->sample_rate);
    return ESP_OK;
}
