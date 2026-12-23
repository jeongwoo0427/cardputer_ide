idf_component_register(
    SRCS "main.c" "ui.c" "ui_files.c" "ui_edit.c" "ui_sysmon.c" "ui_tools.c" "ui_tools_net.c" "ui_tools_ble.c" "ui_tools_ports.c" "ui_tools_volt.c" "ui_usbdrive.c" "ui_keyboard.c" "ui_remote.c" "ui_calc.c" "calc_expr.c" "ui_time.c" "screen_api.c" "repl_api.c" "ui_python.c" "ui_clock.c" "clock_zones.c" "ui_logger.c" "ui_synth.c" "ui_messenger.c" "msg_proto.c" "settings_backup.c" "app_cfg.c" "ui_music.c" "music_dec.c" "icons.c" "device_api.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash fatfs esp_driver_tsens esp_driver_i2s esp_driver_rmt esp_driver_i2c esp_driver_uart esp_driver_gpio esp_driver_ledc bt esp_http_client mbedtls lwip espressif__mdns pf_board pf_ui pf_kbd pf_loader pf_log pf_net pf_usb pf_update pf_runner pf_wasm pf_python pf_synth pf_appapi minimp3 app_update esp_partition spi_flash esp_timer esp_http_server esp_wifi json espcoredump
)
# screen text is truncated to the 30-column display on purpose
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)

# No flash reserve any more: CardputerIDE owns the flash (partitions.csv), no M5Launcher.
target_compile_definitions(${COMPONENT_LIB} PRIVATE CIDE_RESERVE_KB=0)
