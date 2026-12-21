/*
 * Tutorial 15 - Servo motors (C)
 *
 * What you learn
 *   - how a hobby servo works: a pulse every 20 ms, its width (0.5-2.5 ms) sets the angle
 *   - PWM with a 50 Hz timer, through Espressif's iot_servo API (iot_servo.h)
 *   - moving smoothly: small steps instead of one jump
 *
 * Wiring (SG90 and similar): signal (orange) to G2, red to 5V, brown to GND. One small servo
 * is fine on USB power; bigger or several servos need their own 5V supply (GND shared).
 *
 * Keys: Left / Right move by 10 degrees, 0 / 5 / 9 go to 0, 90 and 180, Space sweeps,
 * Enter ends.
 *
 * Same lesson in Python: tutorials/15_servo_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "iot_servo.h"

#define PIN 2
#define BG  0x0000
#define FG  0xFFFF
#define BAR 0xFC60

static float angle = 90;

static void show(void)
{
    char line[24];
    snprintf(line, sizeof line, "%3d deg ", (int)angle);
    bsp_display_text(4, 40, line, FG, BG, 1);
    int w = (int)(angle * 232 / 180);
    bsp_display_fill_rect(4, 70, w, 12, BAR);
    bsp_display_fill_rect(4 + w, 70, 232 - w, 12, 0x2104);
}

static void move_to(float target)
{
    /* 2 degrees every 10 ms: about 0.9 s for the full 180 */
    while (angle != target) {
        angle += target > angle ? 2 : -2;
        if ((target - angle) * (target - angle) < 4) {
            angle = target;
        }
        iot_servo_write_angle(LEDC_LOW_SPEED_MODE, 0, angle);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    show();
}

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);
    bsp_display_text(4, 4, "Servo on G2", FG, BG, 1);
    bsp_display_text(4, 100, "Left/Right 0 5 9 Space Enter", FG, BG, 0);

    servo_config_t cfg = {
        .max_angle = 180,
        .min_width_us = 500,          /* pulse width at 0 degrees */
        .max_width_us = 2500,         /* at 180 degrees */
        .freq = 50,                   /* a pulse every 20 ms */
        .timer_number = LEDC_TIMER_0,
        .channels = {
            .servo_pin = {PIN},
            .ch = {LEDC_CHANNEL_0},
        },
        .channel_number = 1,
    };
    ESP_ERROR_CHECK(iot_servo_init(LEDC_LOW_SPEED_MODE, &cfg));
    iot_servo_write_angle(LEDC_LOW_SPEED_MODE, 0, angle);
    show();

    while (1) {
        bsp_key_event_t ev;
        if (bsp_keyboard_read(&ev, 1000) != ESP_OK || !ev.pressed) {
            continue;
        }
        switch (ev.key) {
        case BSP_KEY_ENTER: iot_servo_deinit(LEDC_LOW_SPEED_MODE); return 0;
        case BSP_KEY_LEFT:  move_to(angle >= 10 ? angle - 10 : 0); break;
        case BSP_KEY_RIGHT: move_to(angle <= 170 ? angle + 10 : 180); break;
        case '0':           move_to(0); break;
        case '5':           move_to(90); break;
        case '9':           move_to(180); break;
        case ' ':           move_to(0); move_to(180); move_to(90); break;
        }
    }
}
