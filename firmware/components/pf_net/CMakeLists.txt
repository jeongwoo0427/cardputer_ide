idf_component_register(
    SRCS "pf_net.c" "pf_http.c" "pf_web.c" "pf_dns.c" "pf_files.c" "pf_auth.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event esp_http_server
    PRIV_REQUIRES pf_log pf_runner pf_board pf_update app_update esp_timer espressif__mdns esp_app_format fatfs nvs_flash lwip mbedtls
)
# names are validated (length-checked) before they are formatted into paths
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
