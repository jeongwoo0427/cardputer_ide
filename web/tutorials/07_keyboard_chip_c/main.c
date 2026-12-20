/*
 * Tutorial 07 - The keyboard chip, over I2C (C)
 *
 * What you learn
 *   - I2C: a two-wire bus where each chip has an address (ESP-IDF i2c_master driver)
 *   - reading and writing a chip's registers (i2c_master_transmit_receive)
 *   - how a keypad scanner works: the TCA8418 scans the key matrix and queues
 *     "key went down / up" events in a FIFO
 *   - turning a matrix position into the key printed on the keyboard
 *
 * Normally the firmware reads this chip for you (tutorial 06). bsp_keyboard_init()
 * hands it to the app instead. Esc still stops the app (the firmware watches the events
 * the app reads) and so does G0.
 *
 * Datasheet: TI TCA8418, "I2C controlled keypad scan IC".
 *
 * Same lesson in Python: tutorials/07_keyboard_chip_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "tca8418";

/* TCA8418 registers */
#define REG_INT_STAT    0x02   /* bit 0 K_INT: key events waiting; write 1 to clear */
#define REG_KEY_LCK_EC  0x03   /* bits 3..0: how many events are in the FIFO */
#define REG_KEY_EVENT_A 0x04   /* reading it takes the oldest event off the FIFO */

/* The chip scans 7 rows x 8 columns; the Cardputer wires them as 4 rows x 14 keys.
 * (Same remap as M5Stack's M5Cardputer library.) The printed keys: */
static const char *const KEYS[4][14] = {
    {"`", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "Del"},
    {"Tab", "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "[", "]", "\\"},
    {"Fn", "Shift", "a", "s", "d", "f", "g", "h", "j", "k", "l", ";", "'", "Enter"},
    {"Ctrl", "Opt", "Alt", "z", "x", "c", "v", "b", "n", "m", ",", ".", "/", "Space"},
};

static i2c_master_dev_handle_t kbd;

static uint8_t read_reg(uint8_t reg)
{
    uint8_t val = 0;
    /* write the register address, then read one byte back, in one transaction */
    ESP_ERROR_CHECK(i2c_master_transmit_receive(kbd, &reg, 1, &val, 1, 100));
    return val;
}

static void write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    ESP_ERROR_CHECK(i2c_master_transmit(kbd, buf, 2, 100));
}

int main(void)
{
    /* 1. take the chip from the firmware, and add it as a device on the internal bus */
    ESP_ERROR_CHECK(bsp_keyboard_init());
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BSP_KEYBOARD_ADDR,   /* 0x34 */
        .scl_speed_hz = 400000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &kbd));
    ESP_LOGI(TAG, "press keys; Esc stops");

    while (1) {
        /* 2. how many events are waiting? */
        int count = read_reg(REG_KEY_LCK_EC) & 0x0F;
        for (int i = 0; i < count; i++) {
            uint8_t ev = read_reg(REG_KEY_EVENT_A);
            /* bit 7: 1 = pressed, 0 = released; bits 6..0: 1 + row * 10 + column */
            int pressed = ev >> 7;
            int code = (ev & 0x7F) - 1;
            int mr = code / 10, mc = code % 10;         /* position in the chip's matrix */
            if (mr >= 7 || mc >= 8) {
                continue;
            }
            int col = mr * 2 + (mc > 3 ? 1 : 0);         /* position on the keyboard */
            int row = mc % 4;
            ESP_LOGI(TAG, "event 0x%02x: %-5s %s (matrix %d,%d -> key row %d col %d)", ev, KEYS[row][col],
                     pressed ? "down" : "up", mr, mc, row, col);
        }
        /* 3. clear the interrupt flag (the chip pulls its INT pin low while it is set) */
        write_reg(REG_INT_STAT, 0x01);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
