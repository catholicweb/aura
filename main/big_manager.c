#include <string.h>
#include "audio_in.h"
#include "big_profile.h"
#include "esp_log.h"
#include "out_auracast.h"
#include "sdkconfig.h"

static const char *TAG = "big_mgr";
static big_profile_t s_active[BIG_MAX];   // what this boot is running, for the web controller
static size_t s_active_n;

// Auracast quality (Kconfig): sampling rate + LC3 octets per 10 ms frame. The capture rate
// (CONFIG_AB_AUDIO_SAMPLE_RATE) follows the same choice because there is no resampler yet.
static void apply_quality(big_profile_t *p)
{
    p->sample_rate = CONFIG_AB_AUDIO_SAMPLE_RATE;
#if CONFIG_AB_AURACAST_QUALITY_SQ_24
    p->octets_per_frame = 60;   // BAP 24_2: 48 kbps
#elif CONFIG_AB_AURACAST_QUALITY_SQ_16
    p->octets_per_frame = 40;   // BAP 16_2: 32 kbps
#endif                          // HQ 48 kHz: the preset's 100 octets (80 kbps)
}

esp_err_t big_manager_start(void)
{
    big_profile_t list[BIG_MAX];
    size_t n = 0;
    esp_err_t e = big_store_load(list, BIG_MAX, &n);
    if (e != ESP_OK || n == 0) {
        // Nothing (valid) saved: defaults from Kconfig. They are not written to NVS, so
        // changing Kconfig still has effect until the web UI saves a configuration.
        n = 0;
#if CONFIG_AB_AURACAST_PRESET_LOW_LATENCY
        big_profile_preset(BIG_PRESET_LOW_LATENCY, CONFIG_AB_AURACAST_NAME,
#else
        big_profile_preset(BIG_PRESET_INTEROP, CONFIG_AB_AURACAST_NAME,
#endif
                           CONFIG_AB_AURACAST_LANG, &list[n++]);
#if CONFIG_AB_AURACAST_LONG_RANGE_BIG
        big_profile_preset(BIG_PRESET_LONG_RANGE, CONFIG_AB_AURACAST_NAME " Far",
                           CONFIG_AB_AURACAST_LANG, &list[n++]);
#endif
        for (size_t i = 0; i < n; i++) apply_quality(&list[i]);
    }

    memcpy(s_active, list, n * sizeof(list[0]));
    s_active_n = n;

    int started = 0;
    esp_err_t first_err = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < n; i++) {
        char msg[64];
        if ((int)i >= out_auracast_max_bigs()) {
            ESP_LOGW(TAG, "BIG %u '%s' skipped: the Bluetooth stack supports %d BIG(s) "
                          "(CONFIG_BT_NIMBLE_ISO_BIG, max 2 on NimBLE)",
                     (unsigned)i, list[i].name, out_auracast_max_bigs());
            continue;
        }
        if (!big_profile_validate(&list[i], msg, sizeof(msg))) {
            ESP_LOGW(TAG, "BIG %u '%s' invalid: %s", (unsigned)i, list[i].name, msg);
            continue;
        }
        audio_source_t *src = audio_in_get(list[i].source_index);
        if (!src) {
            ESP_LOGW(TAG, "BIG %u '%s': no audio source %u", (unsigned)i, list[i].name,
                     (unsigned)list[i].source_index);
            continue;
        }
        esp_err_t s = out_auracast_start(&list[i], src);
        if (s == ESP_OK) {
            started++;
            ESP_LOGI(TAG, "BIG %u '%s': %u Hz, %u us, %u kbps, rtn %u, phy %d", (unsigned)i,
                     list[i].name, (unsigned)list[i].sample_rate, (unsigned)list[i].frame_us,
                     (unsigned)(big_profile_bitrate_bps(&list[i]) / 1000), (unsigned)list[i].rtn,
                     (int)list[i].phy);
        } else if (first_err == ESP_ERR_NOT_FOUND) {
            first_err = s;
        }
    }
    if (!started) return first_err;
    // Phase 2: all sources exist, now bring up advertising + BIG + encoder tasks.
    return out_auracast_go();
}

size_t big_manager_active(big_profile_t *out, size_t max)
{
    size_t n = s_active_n < max ? s_active_n : max;
    memcpy(out, s_active, n * sizeof(s_active[0]));
    return n;
}
