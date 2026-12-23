#pragma once
#include <stdint.h>

/* 16x16 RGB565 colour pixel art (tools/gen-icons.py); 0xF81F = transparent */
#define ICON_KEY 0xF81F
extern const uint16_t icon_apps[256], icon_webui[256], icon_wifi[256], icon_settings[256], icon_about[256],
    icon_hotspot[256], icon_usb[256], icon_files[256], icon_tools[256],
    icon_bt[256], icon_ports[256], icon_audio[256], icon_sensors[256], icon_device[256],
    icon_keyboard[256], icon_remote[256], icon_calc[256], icon_c_prog[256],
    icon_c_elec[256], icon_c_units[256], icon_c_life[256], icon_c_graph[256], icon_lab[256], icon_python[256], icon_clock[256], icon_logger[256], icon_synth[256], icon_messenger[256], icon_music[256];
