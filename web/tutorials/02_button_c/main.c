/*
 * Tutorial 02 - The G0 button (C)
 *
 * What you learn
 *   - configuring a GPIO pin as an input with a pull-up resistor (gpio_config)
 *   - reading it (gpio_get_level)
 *   - telling "just pressed" from "still held" (edge detection)
 *   - ignoring contact bounce (debouncing)
 *
 * The G0 button is the small button on the side of the Cardputer, on GPIO0. When
 * nobody presses it, the pull-up resistor holds the pin at 1 (high); pressing
 * connects it to ground, so it reads 0 (low).
 *
 * Press G0 a few times. The app ends after 5 presses or 20 seconds.
 * (Holding G0 for one second stops any app: press it briefly here.)
 *
 * Same lesson in Python: tutorials/02_button_py
 */
#include <stdio.h>
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "button";

#define BUTTON GPIO_NUM_0

int main(void)
{
    /* gpio_config sets up one or more pins at once: pin_bit_mask has a 1 bit per pin */
    gpio_config_t io = {
        .pin_bit_mask = BIT64(BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,       /* reads 1 when not pressed */
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));          /* stops the app with a message if it fails */

    ESP_LOGI(TAG, "press G0 (5 presses or 20 s)");
    int last = 1;                               /* the level at the previous check */
    int presses = 0;
    int64_t last_change = 0;
    int64_t end = esp_timer_get_time() + 20 * 1000000LL;

    while (presses < 5 && esp_timer_get_time() < end) {
        int now = gpio_get_level(BUTTON);
        int64_t t = esp_timer_get_time();

        /* A mechanical contact "bounces": for a few milliseconds it flickers between
         * 0 and 1. Changes closer than 30 ms to the previous one are ignored. */
        if (now != last && t - last_change > 30000) {
            last_change = t;
            if (now == 0) {                     /* 1 -> 0: it was just pressed */
                presses++;
                ESP_LOGI(TAG, "pressed (%d)", presses);
            } else {                            /* 0 -> 1: let go */
                ESP_LOGI(TAG, "released");
            }
            last = now;
        }
        /* Checking every 5 ms is "polling". Tutorial 06 shows a key queue instead. */
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    ESP_LOGI(TAG, "%d presses, bye", presses);
    return 0;
}
