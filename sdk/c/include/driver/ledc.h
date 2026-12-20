/* CardputerIDE SDK — ESP-IDF driver/ledc.h: PWM outputs (LED brightness, buzzers, servos).
 * A timer sets frequency and resolution; a channel connects a timer to a pin.
 * On the Cardputer timer 1 and channel 1 drive the backlight and are not available;
 * pins: 1-6, 13, 15, 38 (backlight) and 44 (IR LED). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum { LEDC_LOW_SPEED_MODE = 0, LEDC_SPEED_MODE_MAX } ledc_mode_t;
typedef enum { LEDC_TIMER_0 = 0, LEDC_TIMER_1, LEDC_TIMER_2, LEDC_TIMER_3, LEDC_TIMER_MAX } ledc_timer_t;
typedef enum {
    LEDC_CHANNEL_0 = 0, LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3,
    LEDC_CHANNEL_4, LEDC_CHANNEL_5, LEDC_CHANNEL_6, LEDC_CHANNEL_7, LEDC_CHANNEL_MAX
} ledc_channel_t;
typedef enum {
    LEDC_TIMER_1_BIT = 1, LEDC_TIMER_2_BIT, LEDC_TIMER_3_BIT, LEDC_TIMER_4_BIT, LEDC_TIMER_5_BIT,
    LEDC_TIMER_6_BIT, LEDC_TIMER_7_BIT, LEDC_TIMER_8_BIT, LEDC_TIMER_9_BIT, LEDC_TIMER_10_BIT,
    LEDC_TIMER_11_BIT, LEDC_TIMER_12_BIT, LEDC_TIMER_13_BIT, LEDC_TIMER_14_BIT, LEDC_TIMER_BIT_MAX
} ledc_timer_bit_t;
typedef enum { LEDC_AUTO_CLK = 0 } ledc_clk_cfg_t;
typedef enum { LEDC_INTR_DISABLE = 0, LEDC_INTR_FADE_END } ledc_intr_type_t;
typedef enum { LEDC_SLEEP_MODE_NO_ALIVE_NO_PD = 0 } ledc_sleep_mode_t;

/** Timer settings for ledc_timer_config(). */
typedef struct {
    ledc_mode_t speed_mode;           /*!< always LEDC_LOW_SPEED_MODE on the ESP32-S3 */
    ledc_timer_bit_t duty_resolution; /*!< duty range is 0 .. 2^bits */
    ledc_timer_t timer_num;           /*!< LEDC_TIMER_0, 2 or 3 */
    uint32_t freq_hz;                 /*!< PWM frequency */
    ledc_clk_cfg_t clk_cfg;           /*!< LEDC_AUTO_CLK */
    bool deconfigure;                 /*!< not used here */
} ledc_timer_config_t;

/** Channel settings for ledc_channel_config(). */
typedef struct {
    int gpio_num;                     /*!< output pin */
    ledc_mode_t speed_mode;           /*!< LEDC_LOW_SPEED_MODE */
    ledc_channel_t channel;           /*!< LEDC_CHANNEL_0, 2 .. 7 */
    ledc_intr_type_t intr_type;       /*!< LEDC_INTR_DISABLE */
    ledc_timer_t timer_sel;           /*!< a timer set up with ledc_timer_config() */
    uint32_t duty;                    /*!< starting duty */
    int hpoint;                       /*!< where in the period the output goes high (usually 0) */
    ledc_sleep_mode_t sleep_mode;     /*!< not used here */
    struct {
        unsigned int output_invert: 1; /*!< not used here */
    } flags;
} ledc_channel_config_t;

/** Set up a PWM timer (frequency and resolution). */
esp_err_t ledc_timer_config(const ledc_timer_config_t *timer_conf);
/** Connect a channel to a pin and a timer, and start it at the given duty. */
esp_err_t ledc_channel_config(const ledc_channel_config_t *ledc_conf);
/** Set a new duty; it takes effect at ledc_update_duty(). */
esp_err_t ledc_set_duty(ledc_mode_t speed_mode, ledc_channel_t channel, uint32_t duty);
/** Apply the duty given to ledc_set_duty(). */
esp_err_t ledc_update_duty(ledc_mode_t speed_mode, ledc_channel_t channel);
/** The channel's current duty. */
uint32_t ledc_get_duty(ledc_mode_t speed_mode, ledc_channel_t channel);
/** Change a timer's frequency (every channel on it follows). */
esp_err_t ledc_set_freq(ledc_mode_t speed_mode, ledc_timer_t timer_num, uint32_t freq_hz);
/** Stop a channel and hold its pin at idle_level (0 or 1). */
esp_err_t ledc_stop(ledc_mode_t speed_mode, ledc_channel_t channel, uint32_t idle_level);
