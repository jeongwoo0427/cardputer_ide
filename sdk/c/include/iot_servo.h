/* CardputerIDE SDK - servo motors, with the API of Espressif's esp-iot-solution servo
 * component (iot_servo.h). Header only: it drives the LEDC PWM (driver/ledc.h) itself.
 *
 * Wiring (SG90 and similar): signal (orange) to a free pin (G1-G6, G13, G15), red to 5V,
 * brown to GND. Servos draw current bursts; on USB power one small servo is fine, more need
 * their own 5V supply (with GND shared).
 *
 *     servo_config_t cfg = {
 *         .max_angle = 180, .min_width_us = 500, .max_width_us = 2500, .freq = 50,
 *         .timer_number = LEDC_TIMER_0,
 *         .channels = {.servo_pin = {2}, .ch = {LEDC_CHANNEL_0}},
 *         .channel_number = 1,
 *     };
 *     iot_servo_init(LEDC_LOW_SPEED_MODE, &cfg);
 *     iot_servo_write_angle(LEDC_LOW_SPEED_MODE, 0, 90);   // servo 0 to the middle
 *
 * Timer 1 and channel 1 drive the backlight: use the others.
 * Include it from one .c file: the servo state lives in the header.
 */
#pragma once
#include <stdint.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/ledc.h"

/** Pins and LEDC channels of the servos; entry i is servo i. */
typedef struct {
    gpio_num_t servo_pin[LEDC_CHANNEL_MAX];
    ledc_channel_t ch[LEDC_CHANNEL_MAX];
} servo_channel_t;

/** Settings shared by the servos of one iot_servo_init(). */
typedef struct {
    uint16_t max_angle;      /*!< full travel in degrees, usually 180 */
    uint16_t min_width_us;   /*!< pulse at 0 degrees, usually 500 */
    uint16_t max_width_us;   /*!< pulse at max_angle, usually 2500 */
    uint32_t freq;           /*!< pulse rate, 50 Hz for most servos */
    ledc_timer_t timer_number; /*!< LEDC_TIMER_0, 2 or 3 */
    servo_channel_t channels;
    uint8_t channel_number;  /*!< how many servos */
} servo_config_t;

#define IOT_SERVO_DUTY_BITS 14

static servo_config_t s_iot_servo;
static float s_iot_servo_angle[LEDC_CHANNEL_MAX];

/** Set up the servos (they don't move until iot_servo_write_angle()). */
static inline esp_err_t iot_servo_init(ledc_mode_t speed_mode, const servo_config_t *config)
{
    if (!config || config->channel_number < 1 || config->channel_number > LEDC_CHANNEL_MAX ||
        config->max_angle == 0 || config->freq == 0 || config->max_width_us <= config->min_width_us) {
        return ESP_ERR_INVALID_ARG;
    }
    ledc_timer_config_t t = {
        .speed_mode = speed_mode,
        .duty_resolution = (ledc_timer_bit_t)IOT_SERVO_DUTY_BITS,
        .timer_num = config->timer_number,
        .freq_hz = config->freq,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&t);
    if (err != ESP_OK) {
        return err;
    }
    for (int i = 0; i < config->channel_number; i++) {
        ledc_channel_config_t c = {
            .gpio_num = config->channels.servo_pin[i],
            .speed_mode = speed_mode,
            .channel = config->channels.ch[i],
            .timer_sel = config->timer_number,
            .duty = 0,
        };
        err = ledc_channel_config(&c);
        if (err != ESP_OK) {
            return err;
        }
        s_iot_servo_angle[i] = 0;
    }
    s_iot_servo = *config;
    return ESP_OK;
}

/** Move servo `channel` (an index into config.channels) to `angle` degrees. */
static inline esp_err_t iot_servo_write_angle(ledc_mode_t speed_mode, uint8_t channel, float angle)
{
    if (channel >= s_iot_servo.channel_number) {
        return ESP_ERR_INVALID_ARG;
    }
    if (angle < 0) {
        angle = 0;
    }
    if (angle > s_iot_servo.max_angle) {
        angle = s_iot_servo.max_angle;
    }
    float us = s_iot_servo.min_width_us +
               (s_iot_servo.max_width_us - s_iot_servo.min_width_us) * angle / s_iot_servo.max_angle;
    uint32_t duty = (uint32_t)(us * s_iot_servo.freq * (1 << IOT_SERVO_DUTY_BITS) / 1000000.0f);
    esp_err_t err = ledc_set_duty(speed_mode, s_iot_servo.channels.ch[channel], duty);
    if (err == ESP_OK) {
        err = ledc_update_duty(speed_mode, s_iot_servo.channels.ch[channel]);
    }
    if (err == ESP_OK) {
        s_iot_servo_angle[channel] = angle;
    }
    return err;
}

/** The angle last written to servo `channel` (servos don't report their position). */
static inline esp_err_t iot_servo_read_angle(ledc_mode_t speed_mode, uint8_t channel, float *angle)
{
    if (channel >= s_iot_servo.channel_number || !angle) {
        return ESP_ERR_INVALID_ARG;
    }
    *angle = s_iot_servo_angle[channel];
    return ESP_OK;
}

/** Stop the pulses (the servos go limp). */
static inline esp_err_t iot_servo_deinit(ledc_mode_t speed_mode)
{
    for (int i = 0; i < s_iot_servo.channel_number; i++) {
        ledc_stop(speed_mode, s_iot_servo.channels.ch[i], 0);
    }
    s_iot_servo.channel_number = 0;
    return ESP_OK;
}
