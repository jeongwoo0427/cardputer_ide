/*
 * Tutorial 05 - Text on the display (C)
 *
 * What you learn
 *   - writing text with bsp_display_text() (the firmware's fonts)
 *   - formatting numbers into text with snprintf()
 *   - updating part of the screen instead of redrawing all of it
 *
 * ESP-IDF itself has no text drawing: real products use a graphics library such as
 * LVGL, or draw letters from a bitmap font with esp_lcd_panel_draw_bitmap (like
 * tutorial 04). bsp_display_text() is CardputerIDE's shortcut for that.
 *
 * A counter runs for 10 seconds.
 *
 * Same lesson in Python: tutorials/05_text_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

#define BG     BSP_RGB565(16, 18, 26)
#define WHITE  BSP_RGB565(255, 255, 255)
#define ORANGE BSP_RGB565(255, 140, 40)
#define GREY   BSP_RGB565(120, 126, 140)

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);

    /* font 1 = large (12 x 20 pixels a character), font 0 = small (7 x 12) */
    bsp_display_text(8, 6, "Text tutorial", ORANGE, BG, 1);
    bsp_display_text(8, 34, "Small font: 34 characters a line", GREY, BG, 0);

    int64_t start = esp_timer_get_time();
    char buf[32];
    for (int i = 0; i <= 100; i++) {
        int64_t ms = (esp_timer_get_time() - start) / 1000;
        /* snprintf writes formatted text into a buffer, never past its size */
        snprintf(buf, sizeof(buf), "count %3d", i);
        /* the background colour paints over the old text: no flicker, no clearing */
        bsp_display_text(8, 60, buf, WHITE, BG, 1);
        snprintf(buf, sizeof(buf), "%lld.%01lld s", ms / 1000, ms % 1000 / 100);
        bsp_display_text(8, 88, buf, GREY, BG, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    bsp_display_text(8, 116, "done", ORANGE, BG, 0);
    vTaskDelay(pdMS_TO_TICKS(1500));
    return 0;
}
