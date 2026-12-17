idf_component_register(
    SRCS
        "main.c"
        "display.c"
        "aquarium.c"
        "landscapes.c"
        "studio.c"
        "community.c"
        "community_sync.c"
        "community_png.c"
        "control.c"
        "remote.c"
        "ota.c"
    PRIV_REQUIRES
        esp_driver_gpio esp_driver_ledc esp_driver_spi esp_driver_sdspi
        fatfs sdmmc esp_lcd esp_timer esp_event esp_hw_support
        esp_netif esp_wifi esp_http_server esp_http_client
        nvs_flash mbedtls json lwip app_update esp_system esp_rom heap
    EMBED_FILES
        "web/index.html"
        "web/app.css"
        "web/theme.css"
        "web/app.js"
        "web/studio.js"
        "web/landscapes.js"
)
