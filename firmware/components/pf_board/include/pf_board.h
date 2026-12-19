#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "driver/i2c_master.h"

/** The internal I2C bus (keyboard, codec, IMU). Created on first use. */
i2c_master_bus_handle_t pf_board_i2c_bus(void);

/**
 * Probe every 7-bit address on the internal I2C bus.
 *
 * @param found  output array of responding addresses
 * @param max    size of @p found
 * @return number of responding devices, or -1 if the bus could not be created
 */
int pf_board_i2c_scan(uint8_t *found, int max);

typedef struct {
    bool     mounted;
    uint64_t size_bytes;
    int      root_entries;
    char     name[8];
} pf_sd_info_t;

/** Mount the microSD card at /sdcard (read/write). Never formats. */
esp_err_t pf_board_sd_mount(pf_sd_info_t *info);

typedef struct {
    bool present;      /* a cell is connected (voltage looks sane) */
    int  mv;           /* battery voltage */
    int  pct;          /* 0..100, estimated from the voltage */
    bool usb;          /* USB host / power seen */
    bool charging;     /* on USB and not full yet */
} pf_battery_t;

/** Battery state (cached for 2 s; safe from any task). */
void pf_board_battery(pf_battery_t *out);

/** How to tell whether a USB host is connected (set by the USB code). */
void pf_board_set_usb_probe(bool (*fn)(void));

#ifdef __cplusplus
}
#endif
