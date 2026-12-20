/*
 * Tutorial 04 - Drawing on the display (C)
 *
 * What you learn
 *   - getting the display from the board support package: bsp_display_new()
 *   - RGB565 colours: 5 bits red, 6 bits green, 5 bits blue in one uint16_t
 *   - esp_lcd_panel_draw_bitmap(): ESP-IDF's way to put pixels on an LCD panel
 *   - why the bytes of each pixel are swapped before they go to the panel
 *
 * The panel is an ST7789, 240 x 135 pixels, on an SPI bus. esp_lcd sends a block of
 * pixels as raw bytes; the panel expects each pixel's high byte first, while the
 * ESP32 stores a uint16_t low byte first - hence BSP_RGB565_SWAP().
 *
 * You'll see four colour bars, then a gradient drawn line by line, then rectangles.
 *
 * Same lesson in Python: tutorials/04_display_py
 */
#include <stdio.h>
#include "bsp/esp-bsp.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "display";

#define W BSP_LCD_H_RES   /* 240 */
#define H BSP_LCD_V_RES   /* 135 */

/* one line of pixels, in the panel's byte order */
static uint16_t line[W];

/* fill a rectangle by sending the same line of pixels again and again */
static void fill(esp_lcd_panel_handle_t panel, int x, int y, int w, int h, uint16_t color)
{
    for (int i = 0; i < w; i++) {
        line[i] = BSP_RGB565_SWAP(color);
    }
    for (int row = y; row < y + h; row++) {
        /* x_end / y_end are one past the last pixel */
        esp_lcd_panel_draw_bitmap(panel, x, row, x + w, row + 1, line);
    }
}

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));   /* from now on the app owns the screen */

    /* 1. colour bars */
    uint16_t bars[4] = {
        BSP_RGB565(255, 0, 0),      /* red */
        BSP_RGB565(0, 255, 0),      /* green */
        BSP_RGB565(0, 0, 255),      /* blue */
        BSP_RGB565(255, 255, 255),  /* white */
    };
    for (int i = 0; i < 4; i++) {
        fill(panel, i * (W / 4), 0, W / 4, H, bars[i]);
    }
    ESP_LOGI(TAG, "colour bars");
    vTaskDelay(pdMS_TO_TICKS(1500));

    /* 2. a gradient: every pixel of a line is different, so build the line, then send it */
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            uint16_t c = BSP_RGB565(x * 255 / (W - 1), y * 255 / (H - 1), 128);
            line[x] = BSP_RGB565_SWAP(c);
        }
        esp_lcd_panel_draw_bitmap(panel, 0, y, W, y + 1, line);
    }
    ESP_LOGI(TAG, "gradient");
    vTaskDelay(pdMS_TO_TICKS(1500));

    /* 3. rectangles: bsp_display_fill_rect() does the loop above for you
     *    (it takes a plain RGB565 colour: no swap) */
    bsp_display_fill_rect(0, 0, W, H, BSP_RGB565(16, 18, 26));
    for (int i = 0; i < 6; i++) {
        uint16_t c = BSP_RGB565(40 * i, 255 - 40 * i, 200);
        bsp_display_fill_rect(10 + i * 30, 15 + i * 12, 60, 40, c);
    }
    ESP_LOGI(TAG, "rectangles");
    vTaskDelay(pdMS_TO_TICKS(3000));
    return 0;   /* the firmware redraws its own screen */
}
