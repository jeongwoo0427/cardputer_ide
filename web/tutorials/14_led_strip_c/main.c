/*
 * Tutorial 14 - RGB LED strips: WS2812 / NeoPixel (C)
 *
 * What you learn
 *   - addressable LEDs: each LED has its own red, green and blue, set over one data wire
 *   - Espressif's led_strip API: set pixels in a buffer, then refresh() sends them
 *   - colour wheels and animation timing
 *
 * Wiring: the strip's DIN to G2, 5V to 5V, GND to GND (the Grove port has all three; an
 * M5Stack RGB LED unit plugs straight in). If your unit carries the data on the other
 * Grove wire, set PIN to 1. Each LED draws up to 60 mA at full white: on USB power keep
 * strips short or dim (this lesson uses 1/8 brightness).
 *
 * Keys: Up / Down change the speed, Enter ends.
 *
 * Same lesson in Python: tutorials/14_led_strip_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "led_strip.h"
#include "esp_timer.h"

#define PIN        2
#define LEDS       8
#define BRIGHTNESS 32           /* 0-255 */
#define BG 0x0000
#define FG 0xFFFF

/* a hue 0-255 around the colour wheel -> r, g, b */
static void wheel(int pos, int *r, int *g, int *b)
{
    pos &= 255;
    if (pos < 85) {
        *r = 255 - pos * 3, *g = pos * 3, *b = 0;
    } else if (pos < 170) {
        pos -= 85;
        *r = 0, *g = 255 - pos * 3, *b = pos * 3;
    } else {
        pos -= 170;
        *r = pos * 3, *g = 0, *b = 255 - pos * 3;
    }
}

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);
    bsp_display_text(4, 4, "LED strip on G2", FG, BG, 1);
    bsp_display_text(4, 40, "Up / Down: speed, Enter: end", FG, BG, 0);

    led_strip_config_t cfg = {
        .strip_gpio_num = PIN,
        .max_leds = LEDS,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_WS2812,
    };
    led_strip_handle_t strip;
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&cfg, NULL, &strip));

    int speed = 4, offset = 0;
    char line[40];
    while (1) {
        for (int i = 0; i < LEDS; i++) {
            int r, g, b;
            wheel(offset + i * 256 / LEDS, &r, &g, &b);
            led_strip_set_pixel(strip, i, r * BRIGHTNESS / 255, g * BRIGHTNESS / 255, b * BRIGHTNESS / 255);
        }
        led_strip_refresh(strip);
        offset += speed;

        snprintf(line, sizeof line, "speed %2d  ", speed);
        bsp_display_text(4, 70, line, FG, BG, 1);

        bsp_key_event_t ev;
        if (bsp_keyboard_read(&ev, 30) == ESP_OK && ev.pressed) {   /* also the frame delay */
            if (ev.key == BSP_KEY_ENTER) {
                break;
            } else if (ev.key == BSP_KEY_UP && speed < 32) {
                speed++;
            } else if (ev.key == BSP_KEY_DOWN && speed > 0) {
                speed--;
            }
        }
    }
    led_strip_clear(strip);     /* all off */
    led_strip_del(strip);
    return 0;
}
