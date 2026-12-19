idf_component_register(
    SRCS "pf_wasm.c"
    INCLUDE_DIRS "include"
    REQUIRES pf_loader
    PRIV_REQUIRES pf_board espressif__wasm-micro-runtime esp_driver_gpio esp_timer esp_hw_support soc
)
