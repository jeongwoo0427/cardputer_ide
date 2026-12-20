/*
 * Tutorial 10 - The motion sensor (C)
 *
 * What you learn
 *   - reading a sensor's data registers over I2C, several bytes in one go
 *   - putting 16-bit values together from two bytes (little endian, signed)
 *   - scaling raw numbers to real units (here: g, the pull of gravity)
 *   - a tiny physics loop: tilt -> acceleration -> speed -> position
 *
 * The BMI270 (I2C 0x69) measures acceleration on 3 axes. Lying flat, gravity
 * shows up as about +1 g on Z. bsp_imu_init() loads the sensor's config file
 * (it needs one before it measures anything) and sets +-8 g: 4096 counts per g.
 *
 * Tilt the Cardputer to roll the ball. Runs for 30 seconds.
 *
 * Same lesson in Python: tutorials/10_motion_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

#define REG_ACC_X_LSB 0x0C    /* X low, X high, Y low, Y high, Z low, Z high */
#define COUNTS_PER_G  4096.0f

#define BG   BSP_RGB565(16, 18, 26)
#define FG   BSP_RGB565(230, 230, 230)
#define BALL BSP_RGB565(255, 140, 40)
#define R    6

int main(void)
{
    ESP_ERROR_CHECK(bsp_imu_init());
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BSP_IMU_ADDR,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t imu;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &imu));

    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);

    float x = 120, y = 70, vx = 0, vy = 0;
    int64_t end = esp_timer_get_time() + 30 * 1000000LL;
    int frame = 0;
    while (esp_timer_get_time() < end) {
        /* read 6 bytes starting at ACC_X_LSB: the chip moves to the next register itself */
        uint8_t reg = REG_ACC_X_LSB, d[6];
        ESP_ERROR_CHECK(i2c_master_transmit_receive(imu, &reg, 1, d, 6, 100));
        int16_t ax = (int16_t)(d[0] | d[1] << 8);
        int16_t ay = (int16_t)(d[2] | d[3] << 8);
        int16_t az = (int16_t)(d[4] | d[5] << 8);
        float gx = ax / COUNTS_PER_G, gy = ay / COUNTS_PER_G, gz = az / COUNTS_PER_G;

        /* the sensor's X points to the screen's left, its Y down */
        vx = (vx - gx * 1.5f) * 0.96f;          /* 0.96: a little friction */
        vy = (vy + gy * 1.5f) * 0.96f;
        int ox = (int)x, oy = (int)y;
        x += vx;
        y += vy;
        if (x < R) { x = R; vx = -vx * 0.5f; }          /* bounce off the edges */
        if (x > 239 - R) { x = 239 - R; vx = -vx * 0.5f; }
        if (y < 20 + R) { y = 20 + R; vy = -vy * 0.5f; }
        if (y > 134 - R) { y = 134 - R; vy = -vy * 0.5f; }

        bsp_display_fill_rect(ox - R, oy - R, 2 * R, 2 * R, BG);
        bsp_display_fill_rect((int)x - R, (int)y - R, 2 * R, 2 * R, BALL);
        if (frame++ % 10 == 0) {
            char t[40];
            snprintf(t, sizeof(t), "x %+.2f  y %+.2f  z %+.2f g", gx, gy, gz);
            bsp_display_text(4, 2, t, FG, BG, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(20));          /* ~50 frames a second */
    }
    return 0;
}
