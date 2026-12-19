idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES pf_board pf_ui pf_loader pf_log pf_net app_update esp_partition spi_flash esp_timer
)
