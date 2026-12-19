idf_component_register(
    SRCS "pf_usb.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_netif
    PRIV_REQUIRES nvs_flash esp_driver_usb_serial_jtag esp_system esp_hw_support pf_board pf_net espressif__esp_tinyusb
)
