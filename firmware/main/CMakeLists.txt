idf_component_register(
    SRCS "main.c" "ui.c" "icons.c"
    INCLUDE_DIRS "."
    REQUIRES pf_board pf_ui pf_kbd pf_loader pf_log pf_net pf_runner pf_wasm app_update esp_partition spi_flash esp_timer espressif__qrcode
)
# screen text is truncated to the 30-column display on purpose
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)

# Flash reserve (see main.c): image ~1.9 MB so Launcher gives a partition with
# room to grow. When code grows, lower this by the same amount.
if(CPX_NO_PYTHON)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CPX_RESERVE_KB=0)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE CPX_RESERVE_KB=800)
endif()
