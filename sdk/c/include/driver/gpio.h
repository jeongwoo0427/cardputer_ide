/* CardputerIDE SDK — subset of ESP-IDF driver/gpio.h (same names, values, signatures) */
#pragma once
#include <stdint.h>
#include "esp_err.h"

/** A GPIO pin number (GPIO_NUM_0 ... ). */
typedef int gpio_num_t;
/* GPIO numbers by name, as in ESP-IDF */
#define GPIO_NUM_0  0
#define GPIO_NUM_1  1
#define GPIO_NUM_2  2
#define GPIO_NUM_3  3
#define GPIO_NUM_4  4
#define GPIO_NUM_5  5
#define GPIO_NUM_6  6
#define GPIO_NUM_8  8
#define GPIO_NUM_9  9
#define GPIO_NUM_10 10
#define GPIO_NUM_13 13
#define GPIO_NUM_15 15
#define GPIO_NUM_38 38
#define GPIO_NUM_44 44
#define GPIO_NUM_NC (-1)

/** A 32-bit value with only bit n set. */
#define BIT(n) (1UL << (n))
/** A 64-bit value with only bit n set: what gpio_config_t.pin_bit_mask takes. */
#define BIT64(n) (1ULL << (n))

/** What a pin does (gpio_config_t.mode). */
typedef enum {
    GPIO_MODE_DISABLE         = 0,  /*!< neither input nor output */
    GPIO_MODE_INPUT           = 1,  /*!< input only: read it with gpio_get_level() */
    GPIO_MODE_OUTPUT          = 2,  /*!< output only: drive it with gpio_set_level() */
    GPIO_MODE_OUTPUT_OD       = 6,  /*!< open-drain output: pulls low or lets go (needs a pull-up) */
    GPIO_MODE_INPUT_OUTPUT_OD = 7,  /*!< open-drain output that can also be read back */
    GPIO_MODE_INPUT_OUTPUT    = 3,  /*!< output that can also be read back */
} gpio_mode_t;

/** The chip's internal pull-up resistor (about 45 kOhm to 3.3 V): an input reads 1 when nothing drives it. */
typedef enum { GPIO_PULLUP_DISABLE = 0, GPIO_PULLUP_ENABLE = 1 } gpio_pullup_t;
/** The chip's internal pull-down resistor: an input reads 0 when nothing drives it. */
typedef enum { GPIO_PULLDOWN_DISABLE = 0, GPIO_PULLDOWN_ENABLE = 1 } gpio_pulldown_t;
/** When a pin raises an interrupt (apps poll instead: keep GPIO_INTR_DISABLE). */
typedef enum {
    GPIO_INTR_DISABLE    = 0,  /*!< no interrupt */
    GPIO_INTR_POSEDGE    = 1,  /*!< on 0 -> 1 */
    GPIO_INTR_NEGEDGE    = 2,  /*!< on 1 -> 0 */
    GPIO_INTR_ANYEDGE    = 3,  /*!< on any change */
    GPIO_INTR_LOW_LEVEL  = 4,  /*!< while it reads 0 */
    GPIO_INTR_HIGH_LEVEL = 5,  /*!< while it reads 1 */
} gpio_int_type_t;

/** Settings for gpio_config(): the same for every pin in pin_bit_mask. */
typedef struct {
    uint64_t        pin_bit_mask;  /*!< one bit per pin: BIT64(GPIO_NUM_4) | BIT64(GPIO_NUM_5) */
    gpio_mode_t     mode;          /*!< input, output, open drain ... */
    gpio_pullup_t   pull_up_en;    /*!< internal pull-up on or off */
    gpio_pulldown_t pull_down_en;  /*!< internal pull-down on or off */
    gpio_int_type_t intr_type;     /*!< interrupt type (GPIO_INTR_DISABLE) */
} gpio_config_t;

/** Set up the pins in pGPIOConfig->pin_bit_mask. ESP_ERR_INVALID_ARG for the flash and
 *  USB pins (19, 20, 26-32). Free pins: G1-G6, G13, G15 (top header and Grove). The
 *  display, SD card and keyboard pins are not blocked, but changing them upsets the firmware. */
esp_err_t gpio_config(const gpio_config_t *pGPIOConfig);
/** Drive an output pin: level 0 = low (0 V), 1 = high (3.3 V). */
esp_err_t gpio_set_level(gpio_num_t gpio_num, uint32_t level);
/** Read a pin: 0 or 1. */
int       gpio_get_level(gpio_num_t gpio_num);
