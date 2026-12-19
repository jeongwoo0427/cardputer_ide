idf_component_register(
    SRCS "pf_update.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_http_client esp_https_ota mbedtls app_update esp_event esp_netif esp_timer nvs_flash json
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
