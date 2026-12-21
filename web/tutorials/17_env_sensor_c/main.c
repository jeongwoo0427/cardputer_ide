/*
 * Tutorial 17 - Weather station: temperature, humidity, air pressure (C)
 *
 * What you learn
 *   - Grove sensors on I2C: a second bus on the Grove port (SDA G2, SCL G1)
 *   - finding what's plugged in: i2c_master_probe() and chip ids
 *   - ready-made drivers: sht3x.h (SHT30 / SHT40) and bmp280.h, header only - open them
 *     (F12) to see the registers and formulas behind each reading
 *   - turning pressure into altitude
 *
 * Plug an M5Stack ENV II, ENV III or ENV IV unit (or any SHT3x / SHT4x / BMP280 board) into
 * the Grove port. ENV III's pressure chip (QMP6988) isn't covered; its SHT30 is.
 *
 * Same lesson in Python: tutorials/17_env_sensor_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "sht3x.h"
#include "bmp280.h"

#define BG  0x0000
#define FG  0xFFFF
#define DIM 0x8410
#define HI  0xFC60

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);
    bsp_display_text(4, 4, "Weather station", FG, BG, 1);

    i2c_master_bus_config_t bc = {
        .i2c_port = 1,
        .sda_io_num = 2,
        .scl_io_num = 1,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = 1,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &bus));

    /* which chips answer? */
    sht3x_t sht;
    bool have_sht = i2c_master_probe(bus, SHT3X_ADDR, 50) == ESP_OK;
    if (have_sht) {
        sht3x_init(&sht, bus, SHT3X_ADDR, SHT_MODEL_SHT3X);
        if (sht3x_read(&sht, NULL, NULL) != ESP_OK) {          /* not an SHT3x: try SHT4x */
            sht.model = SHT_MODEL_SHT4X;
            have_sht = sht3x_read(&sht, NULL, NULL) == ESP_OK;
        }
    }
    bmp280_t bmp;
    bool have_bmp = (i2c_master_probe(bus, BMP280_ADDR, 50) == ESP_OK && bmp280_init(&bmp, bus, BMP280_ADDR) == ESP_OK) ||
                    (i2c_master_probe(bus, BMP280_ADDR_ALT, 50) == ESP_OK && bmp280_init(&bmp, bus, BMP280_ADDR_ALT) == ESP_OK);

    char line[40];
    snprintf(line, sizeof line, "%s%s", have_sht ? (sht.model == SHT_MODEL_SHT4X ? "SHT4x " : "SHT3x ") : "",
             have_bmp ? "BMP280" : "");
    bsp_display_text(4, 26, have_sht || have_bmp ? line : "no sensor on the Grove port", DIM, BG, 0);
    if (!have_sht && !have_bmp) {
        vTaskDelay(pdMS_TO_TICKS(4000));
        return 1;
    }
    bsp_display_text(4, 122, "Enter ends", DIM, BG, 0);

    while (1) {
        float t, rh, t2, pa;
        if (have_sht && sht3x_read(&sht, &t, &rh) == ESP_OK) {
            snprintf(line, sizeof line, "%5.1f C  %4.1f %%  ", t, rh);
            bsp_display_text(4, 46, line, HI, BG, 1);
        }
        if (have_bmp && bmp280_read(&bmp, &t2, &pa) == ESP_OK) {
            snprintf(line, sizeof line, "%7.1f hPa  ", pa / 100);
            bsp_display_text(4, 74, line, FG, BG, 1);
            snprintf(line, sizeof line, "~%.0f m above sea level  ", bmp280_altitude(pa, 101325));
            bsp_display_text(4, 100, line, DIM, BG, 0);
            if (!have_sht) {
                snprintf(line, sizeof line, "%5.1f C  ", t2);
                bsp_display_text(4, 46, line, HI, BG, 1);
            }
        }
        bsp_key_event_t ev;
        if (bsp_keyboard_read(&ev, 1000) == ESP_OK && ev.pressed && ev.key == BSP_KEY_ENTER) {
            break;
        }
    }
    return 0;
}
