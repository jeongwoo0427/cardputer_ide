/*
 * Tutorial 03 - Backlight brightness with PWM (C)
 *
 * What you learn
 *   - PWM (pulse width modulation): switching a pin on and off very fast, where the
 *     share of "on" time (the duty) sets how bright an LED looks
 *   - the ESP32-S3's LEDC peripheral: a timer (frequency, resolution) and a channel
 *     (pin + duty) - ledc_timer_config, ledc_channel_config, ledc_set_duty,
 *     ledc_update_duty
 *
 * The screen's backlight is on GPIO38. The firmware drives it with LEDC timer 1 /
 * channel 1; this app takes the pin with timer 0 / channel 0 for as long as it runs
 * (the firmware gets it back when the app ends). The backlight driver chip only
 * dims well at low PWM frequencies, so this uses 256 Hz.
 *
 * Watch the screen fade out and back in three times.
 *
 * Same lesson in Python: tutorials/03_backlight_py
 */
#include <stdio.h>
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "backlight";

#define BACKLIGHT_GPIO 38
#define DUTY_BITS      LEDC_TIMER_10_BIT     /* duty from 0 to 1024 */
#define DUTY_MAX       1024

static void set_duty(uint32_t duty)
{
    /* set_duty stores the value; update_duty makes the hardware use it */
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
}

int main(void)
{
    /* 1. a timer: 256 Hz, 10-bit duty */
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,   /* the only mode on the ESP32-S3 */
        .duty_resolution = DUTY_BITS,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 256,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    /* 2. a channel: connects the timer to the pin, starting fully on */
    ledc_channel_config_t channel = {
        .gpio_num = BACKLIGHT_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = DUTY_MAX,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));

    for (int round = 1; round <= 3; round++) {
        ESP_LOGI(TAG, "fade %d of 3", round);
        /* Our eyes see brightness roughly on a log scale, so a duty that grows with
         * the square of the step looks like an even fade. */
        for (int step = 32; step >= 0; step--) {
            set_duty((uint32_t)(step * step * DUTY_MAX / (32 * 32)));
            vTaskDelay(pdMS_TO_TICKS(25));
        }
        for (int step = 0; step <= 32; step++) {
            set_duty((uint32_t)(step * step * DUTY_MAX / (32 * 32)));
            vTaskDelay(pdMS_TO_TICKS(25));
        }
    }
    ESP_LOGI(TAG, "done: the firmware takes the backlight back");
    return 0;
}
