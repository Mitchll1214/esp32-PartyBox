# PartyBox firmware: ESP-IDF dependent layer (Wi-Fi, HTTP, WebSocket, OTA).
#
# The game logic itself lives in components/partybox_core and is host testable.
# The web client is gzipped at build time by tools/build_web_assets.js into
# web_assets.c / web_assets.h, which are committed so a plain idf.py build works
# without Node installed.

idf_component_register(
    SRCS
        "main.c"
        "pb_wifi.c"
        "pb_clients.c"
        "pb_storage.c"
        "pb_ws.c"
        "pb_http.c"
        "pb_ota.c"
        "web_assets.c"
    INCLUDE_DIRS "."
    REQUIRES
        partybox_core
        esp_wifi
        esp_http_server
        esp_https_ota
        esp_netif
        esp_event
        nvs_flash
        spiffs
        app_update
        json
    PRIV_REQUIRES
        mbedtls
        esp_timer
        spi_flash
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter)
