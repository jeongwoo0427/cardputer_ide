/* CardputerIDE SDK - Espressif's led_strip component (v2 API): WS2812 / SK6812 RGB LED strips.
 * Wire the strip's DIN to a free pin (G1-G6, G13, G15), 5V and GND to the Grove port.
 * Up to two strips of up to 512 LEDs; the firmware picks the RMT settings, so
 * led_strip_rmt_config_t is accepted but not used.
 *
 *     led_strip_config_t cfg = {.strip_gpio_num = 2, .max_leds = 8};
 *     led_strip_handle_t strip;
 *     led_strip_new_rmt_device(&cfg, NULL, &strip);
 *     led_strip_set_pixel(strip, 0, 255, 0, 0);    // first LED red
 *     led_strip_refresh(strip);                    // send the colours
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct led_strip_t *led_strip_handle_t;

typedef enum {
    LED_PIXEL_FORMAT_GRB,     /*!< 3 bytes a LED (WS2812) */
    LED_PIXEL_FORMAT_GRBW,    /*!< 4 bytes a LED (SK6812 RGBW) */
    LED_PIXEL_FORMAT_INVALID
} led_pixel_format_t;

typedef enum { LED_MODEL_WS2812, LED_MODEL_SK6812, LED_MODEL_INVALID } led_model_t;

/** Strip settings for led_strip_new_rmt_device(). */
typedef struct {
    int strip_gpio_num;                 /*!< DIN pin: 1-6, 13 or 15 */
    uint32_t max_leds;                  /*!< LEDs on the strip (1-512) */
    led_pixel_format_t led_pixel_format; /*!< LED_PIXEL_FORMAT_GRB (default) or _GRBW */
    led_model_t led_model;              /*!< WS2812 and SK6812 use the same timing */
    struct {
        uint32_t invert_out: 1;         /*!< not used here */
    } flags;
} led_strip_config_t;

/** RMT settings: chosen by the firmware on the Cardputer (pass NULL). */
typedef struct {
    int clk_src;
    uint32_t resolution_hz;
    size_t mem_block_symbols;
    struct {
        uint32_t with_dma: 1;
    } flags;
} led_strip_rmt_config_t;

/** Set up a strip. ESP_ERR_INVALID_ARG: pin not allowed or too many LEDs; ESP_ERR_NO_MEM: two
 *  strips are already in use. */
esp_err_t led_strip_new_rmt_device(const led_strip_config_t *led_config, const led_strip_rmt_config_t *rmt_config,
                                   led_strip_handle_t *ret_strip);
/** Set one LED's colour (0-255 each) in the buffer; led_strip_refresh() shows it. */
esp_err_t led_strip_set_pixel(led_strip_handle_t strip, uint32_t index, uint32_t red, uint32_t green, uint32_t blue);
/** The same for RGBW strips. */
esp_err_t led_strip_set_pixel_rgbw(led_strip_handle_t strip, uint32_t index, uint32_t red, uint32_t green,
                                   uint32_t blue, uint32_t white);
/** Send the buffer to the strip. */
esp_err_t led_strip_refresh(led_strip_handle_t strip);
/** Turn every LED off (clears the buffer and refreshes). */
esp_err_t led_strip_clear(led_strip_handle_t strip);
/** Free the strip (done for you when the app ends). */
esp_err_t led_strip_del(led_strip_handle_t strip);
