idf_component_register(
    SRCS "pf_board.c" "pf_crumb.c" "pf_power.c" "pf_idle.c" "pf_arena.c" "pf_tasks.c" "pf_volume.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2c esp_driver_spi esp_driver_sdspi fatfs sdmmc esp_adc esp_timer
    PRIV_REQUIRES esp_driver_ledc esp_driver_gpio nvs_flash
)
