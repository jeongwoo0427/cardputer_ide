# Device API for apps (C/WebAssembly and Python share it): display, backlight, LEDC,
# ADC, I2C, keyboard, audio, motion sensor. Everything an app takes is given back by
# pf_appapi_reset() when the app ends.
idf_component_register(
    SRCS "pf_appapi.c" "pf_appapi_http.c" "pf_appapi_parts.c" "pf_appapi_synth.c"
    INCLUDE_DIRS "include"
    REQUIRES pf_kbd esp_driver_i2c
    PRIV_REQUIRES pf_synth pf_board pf_ui esp_driver_ledc esp_driver_i2s esp_driver_gpio esp_timer esp_http_client mbedtls esp_driver_rmt esp_rom
)
