#include <stdlib.h>
#include <string.h>
#include "big_profile.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "big_store";

#define NS "aura"
#define KEY "bigs"
#define STORE_VERSION 1

typedef struct {
    uint16_t version;
    uint16_t item_size;
    uint8_t count;
    uint8_t pad[3];
} hdr_t;

esp_err_t big_store_save(const big_profile_t *list, size_t count)
{
    if (count > BIG_MAX) return ESP_ERR_INVALID_ARG;
    size_t len = sizeof(hdr_t) + count * sizeof(big_profile_t);
    uint8_t *buf = calloc(1, len);
    if (!buf) return ESP_ERR_NO_MEM;
    hdr_t *h = (hdr_t *)buf;
    h->version = STORE_VERSION;
    h->item_size = sizeof(big_profile_t);
    h->count = (uint8_t)count;
    if (count) memcpy(buf + sizeof(hdr_t), list, count * sizeof(big_profile_t));

    nvs_handle_t nvs;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &nvs);
    if (e == ESP_OK) {
        e = nvs_set_blob(nvs, KEY, buf, len);
        if (e == ESP_OK) e = nvs_commit(nvs);
        nvs_close(nvs);
    }
    free(buf);
    if (e != ESP_OK) ESP_LOGE(TAG, "save failed: %s", esp_err_to_name(e));
    return e;
}

esp_err_t big_store_load(big_profile_t *list, size_t max, size_t *count)
{
    *count = 0;
    nvs_handle_t nvs;
    esp_err_t e = nvs_open(NS, NVS_READONLY, &nvs);
    if (e == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (e != ESP_OK) return e;

    size_t len = 0;
    e = nvs_get_blob(nvs, KEY, NULL, &len);
    if (e == ESP_ERR_NVS_NOT_FOUND) {
        nvs_close(nvs);
        return ESP_ERR_NOT_FOUND;
    }
    if (e != ESP_OK || len < sizeof(hdr_t) || len > sizeof(hdr_t) + BIG_MAX * sizeof(big_profile_t)) {
        nvs_close(nvs);
        return e != ESP_OK ? e : ESP_ERR_INVALID_SIZE;
    }
    uint8_t *buf = malloc(len);
    if (!buf) {
        nvs_close(nvs);
        return ESP_ERR_NO_MEM;
    }
    e = nvs_get_blob(nvs, KEY, buf, &len);
    nvs_close(nvs);
    if (e != ESP_OK) {
        free(buf);
        return e;
    }

    hdr_t h;
    memcpy(&h, buf, sizeof(h));
    if (h.version != STORE_VERSION || h.item_size != sizeof(big_profile_t) ||
        len != sizeof(hdr_t) + (size_t)h.count * sizeof(big_profile_t)) {
        ESP_LOGW(TAG, "stored profiles have another layout, ignoring");
        free(buf);
        return ESP_ERR_INVALID_VERSION;
    }
    size_t n = h.count < max ? h.count : max;
    for (size_t i = 0; i < n; i++)
        memcpy(&list[i], buf + sizeof(hdr_t) + i * sizeof(big_profile_t), sizeof(big_profile_t));
    *count = n;
    free(buf);
    return ESP_OK;
}
