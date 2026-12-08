idf_component_register(
    SRCS "main.c" "wifi.c" "ota_github.c"
         "audio_in.c" "mic_i2s.c" "src_tone.c"
         "lc3_enc.c" "out_auracast.c" "auracast_adv.c"
         "big_profile.c" "big_store.c" "big_manager.c" "codec_es8311.c" "ble_host.c"
         "auracast_parse.c" "auracast_scan.c" "usb_out.c"
         "cfg_json.c" "app_cfg.c" "cfg_gatt.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_https_ota
             esp_http_client esp-tls app_update esp_app_format
             esp_driver_i2s esp_driver_gpio esp_ringbuf soc esp_timer esp_driver_i2c bt)
