idf_component_register(
    SRCS "main.c" "ui.c" "icons.c" "device_api.c"
    INCLUDE_DIRS "."
    REQUIRES pf_board pf_ui pf_kbd pf_loader pf_log pf_net pf_usb pf_update pf_runner pf_wasm app_update esp_partition spi_flash esp_timer espressif__qrcode esp_http_server esp_wifi json espcoredump
)
# screen text is truncated to the 30-column display on purpose
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)

# No flash reserve any more: CardputerIDE owns the flash (partitions.csv), no M5Launcher.
target_compile_definitions(${COMPONENT_LIB} PRIVATE CIDE_RESERVE_KB=0)
