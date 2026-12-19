idf_component_register(
    SRCS "pf_net.c" "pf_http.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event esp_http_server
    PRIV_REQUIRES pf_log pf_runner espressif__mdns esp_app_format fatfs
)
