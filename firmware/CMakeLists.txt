cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "0.11.11")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# USB drive (MSC) next to the USB network (ECM). The MSC class is switched on for
# TinyUSB here, not in menuconfig: esp_tinyusb's own MSC storage code (which mounts
# FAT itself) stays out, pf_usb answers the MSC callbacks with the raw SD card.
idf_build_set_property(COMPILE_DEFINITIONS "CONFIG_TINYUSB_MSC_ENABLED=1" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "CONFIG_TINYUSB_MSC_BUFSIZE=512" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "CONFIG_TINYUSB_DESC_MSC_STRING=\"CardputerIDE SD card\"" APPEND)

project(cardputer_ide)
