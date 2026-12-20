/*
 * Tutorial 09 - Battery voltage with the ADC (C)
 *
 * What you learn
 *   - the ADC (analog to digital converter): measures a voltage on a pin as a number
 *     from 0 to 4095
 *   - ESP-IDF's oneshot ADC driver: a unit, a channel with an input range, a reading
 *   - calibration: the chip's factory data turns raw readings into millivolts
 *   - a voltage divider: the battery (up to 4.2 V) goes through two equal resistors,
 *     so the pin sees half of it
 *
 * The battery is on GPIO10 = ADC1 channel 9. The firmware reads it too; that's fine.
 * Shows the battery voltage and a rough charge level for 20 seconds.
 *
 * Same lesson in Python: tutorials/09_battery_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali_scheme.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "battery";

#define BG    BSP_RGB565(16, 18, 26)
#define FG    BSP_RGB565(230, 230, 230)
#define GOOD  BSP_RGB565(110, 220, 130)
#define LOW   BSP_RGB565(255, 105, 95)

/* a Li-ion cell at rest: about 4.2 V full, 3.3 V empty (rough, and not linear) */
static int percent(int mv)
{
    int p = (mv - 3300) * 100 / (4200 - 3300);
    return p < 0 ? 0 : p > 100 ? 100 : p;
}

int main(void)
{
    /* 1. the ADC unit */
    adc_oneshot_unit_handle_t adc;
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &adc));

    /* 2. the channel and its range: 12 dB attenuation measures up to ~3.1 V */
    adc_oneshot_chan_cfg_t chan_cfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, BSP_BATTERY_ADC_CH, &chan_cfg));

    /* 3. calibration for this channel and range */
    adc_cali_handle_t cali;
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = BSP_BATTERY_ADC_CH,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali));

    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);
    bsp_display_text(8, 6, "Battery", FG, BG, 1);

    for (int t = 0; t < 40; t++) {
        /* average 16 readings: single readings jump by a few millivolts */
        int sum = 0;
        for (int i = 0; i < 16; i++) {
            int raw, mv;
            ESP_ERROR_CHECK(adc_oneshot_read(adc, BSP_BATTERY_ADC_CH, &raw));
            ESP_ERROR_CHECK(adc_cali_raw_to_voltage(cali, raw, &mv));
            sum += mv;
        }
        int pin_mv = sum / 16;
        int bat_mv = pin_mv * 2;            /* undo the 1:2 divider */
        int pct = percent(bat_mv);

        char text[40];
        snprintf(text, sizeof(text), "%d.%03d V  %3d %%", bat_mv / 1000, bat_mv % 1000, pct);
        bsp_display_text(8, 40, text, FG, BG, 1);
        snprintf(text, sizeof(text), "pin %d mV (half the battery)", pin_mv);
        bsp_display_text(8, 68, text, FG, BG, 0);
        /* a bar: green above 20 %, red below */
        int w = 220 * pct / 100;
        bsp_display_fill_rect(10, 95, w, 20, pct > 20 ? GOOD : LOW);
        bsp_display_fill_rect(10 + w, 95, 220 - w, 20, BSP_RGB565(40, 44, 58));
        if (t % 4 == 0) {
            ESP_LOGI(TAG, "%d mV, about %d %%", bat_mv, pct);
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    adc_cali_delete_scheme_curve_fitting(cali);
    adc_oneshot_del_unit(adc);
    return 0;
}
