idf_component_register(
    SRCS "pf_loader.c" "pf_runner.c"
    INCLUDE_DIRS "include"
    REQUIRES espressif__elf_loader esp_driver_gpio esp_timer pf_log
)
