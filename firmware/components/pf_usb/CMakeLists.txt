idf_component_register(
    SRCS "pf_usb.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_netif sdmmc
    PRIV_REQUIRES sdmmc esp_timer nvs_flash esp_driver_usb_serial_jtag esp_system esp_hw_support pf_board pf_net espressif__esp_tinyusb
)

# pf_usb.c sends the next queued frame when an ECM IN transfer completes
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=netd_xfer_cb")
