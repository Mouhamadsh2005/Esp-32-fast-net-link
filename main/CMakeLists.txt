idf_component_register(
    SRCS "main.c" "storage.c" "wifi_manager.c" "web_server.c" "dns_server.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "index.html"
    REQUIRES nvs_flash esp_wifi esp_netif esp_http_server lwip esp_event esp_timer mdns
)
