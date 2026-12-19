idf_component_register(
    SRCS "pf_ui.c" "font8x8.c" "font_aa.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_lcd esp_driver_spi esp_driver_gpio pf_board
)
