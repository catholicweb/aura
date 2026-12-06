idf_component_register(
    SRCS "main.c" "wifi.c" "ota_github.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_https_ota
             esp_http_client esp-tls app_update esp_app_format)
