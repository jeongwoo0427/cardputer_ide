#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
typedef int i2c_master_bus_handle_t;   /* opaque handle owned by the platform */
typedef int i2c_master_dev_handle_t;
typedef struct {
    int i2c_port; int sda_io_num; int scl_io_num; int clk_source; int glitch_ignore_cnt;
    struct { unsigned enable_internal_pullup : 1; } flags;
} i2c_master_bus_config_t;
typedef struct { int dev_addr_length; uint16_t device_address; uint32_t scl_speed_hz; } i2c_device_config_t;
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *ret);
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus, const i2c_device_config_t *cfg, i2c_master_dev_handle_t *ret);
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t dev, const uint8_t *w, size_t wlen, uint8_t *r, size_t rlen, int timeout_ms);
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus);
