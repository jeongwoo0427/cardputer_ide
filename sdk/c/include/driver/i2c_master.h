/* CardputerIDE SDK — ESP-IDF driver/i2c_master.h: talk to I2C chips.
 * Two buses: the internal one (SDA 8 / SCL 9, from bsp_i2c_get_handle()) with the
 * keyboard (0x34), the audio codec (0x18) and the motion sensor (0x69); and Grove
 * (SDA 2 / SCL 1) for your own sensors, made with i2c_new_master_bus(). */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/gpio.h"

typedef int i2c_port_num_t;
#define I2C_NUM_0 0
#define I2C_NUM_1 1
typedef enum { I2C_ADDR_BIT_LEN_7 = 0, I2C_ADDR_BIT_LEN_10 } i2c_addr_bit_len_t;
typedef int i2c_clock_source_t;
#define I2C_CLK_SRC_DEFAULT 0
/** A bus (from i2c_new_master_bus or bsp_i2c_get_handle). */
typedef struct i2c_master_bus_t *i2c_master_bus_handle_t;
/** A chip on a bus (from i2c_master_bus_add_device). */
typedef struct i2c_master_dev_t *i2c_master_dev_handle_t;

typedef struct {
    i2c_port_num_t i2c_port;          /*!< I2C_NUM_1 for Grove */
    gpio_num_t sda_io_num;            /*!< 2 on Grove */
    gpio_num_t scl_io_num;            /*!< 1 on Grove */
    i2c_clock_source_t clk_source;    /*!< I2C_CLK_SRC_DEFAULT */
    uint8_t glitch_ignore_cnt;        /*!< usually 7 */
    int intr_priority;                /*!< 0 */
    size_t trans_queue_depth;         /*!< 0 */
    struct {
        uint32_t enable_internal_pullup: 1; /*!< 1 unless your module has pull-ups */
        uint32_t allow_pd: 1;
    } flags;
} i2c_master_bus_config_t;

typedef struct {
    i2c_addr_bit_len_t dev_addr_length; /*!< I2C_ADDR_BIT_LEN_7 */
    uint16_t device_address;            /*!< the chip's 7-bit address */
    uint32_t scl_speed_hz;              /*!< 100000 or 400000 */
    uint32_t scl_wait_us;               /*!< 0 */
    struct {
        uint32_t disable_ack_check: 1;
    } flags;
} i2c_device_config_t;

/** Make a bus on the Grove pins (SDA 2, SCL 1). */
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *bus_config, i2c_master_bus_handle_t *ret_bus_handle);
/** Give a bus back (remove its devices first). */
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t bus_handle);
/** Add a chip at an address; use the device handle for transfers. */
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t bus_handle, const i2c_device_config_t *dev_config,
                                    i2c_master_dev_handle_t *ret_handle);
/** Remove a chip from its bus. */
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t handle);
/** Write bytes to the chip (often: register address, then values). */
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t i2c_dev, const uint8_t *write_buffer, size_t write_size,
                              int xfer_timeout_ms);
/** Read bytes from the chip. */
esp_err_t i2c_master_receive(i2c_master_dev_handle_t i2c_dev, uint8_t *read_buffer, size_t read_size,
                             int xfer_timeout_ms);
/** Write, then read without letting go of the bus (read a register: write its address, read its value). */
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t i2c_dev, const uint8_t *write_buffer, size_t write_size,
                                      uint8_t *read_buffer, size_t read_size, int xfer_timeout_ms);
/** ESP_OK if a chip answers at this address. */
esp_err_t i2c_master_probe(i2c_master_bus_handle_t bus_handle, uint16_t address, int xfer_timeout_ms);
