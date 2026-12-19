idf_component_register(
    SRCS "main.c" "ui.c"
    INCLUDE_DIRS "."
    REQUIRES pf_board pf_ui pf_kbd pf_loader pf_log pf_net pf_runner pf_wasm app_update esp_partition spi_flash esp_timer espressif__qrcode
)
# screen text is truncated to the 30-column display on purpose
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
