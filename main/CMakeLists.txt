idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_wifi
        esp_netif
        esp_event
        nvs_flash
        esp_http_server
        esp_timer
        led_strip
        app_update
        esp_partition
    PRIV_REQUIRES
        esp_littlefs
)