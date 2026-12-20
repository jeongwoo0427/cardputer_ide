/* CardputerIDE SDK — ESP-IDF esp_lcd_panel_ops.h: drawing on an LCD panel. */
#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "esp_lcd_types.h"

/**
 * Draw a block of pixels: columns x_start..x_end-1, rows y_start..y_end-1.
 * color_data holds (x_end - x_start) * (y_end - y_start) RGB565 pixels in the order the
 * panel takes them: high byte first (swap the bytes of a uint16_t colour, see
 * BSP_RGB565_SWAP). The Cardputer's panel is 240 x 135.
 */
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel, int x_start, int y_start, int x_end, int y_end,
                                    const void *color_data);
/** Turn the panel's display on or off (the backlight is separate: bsp_display_backlight_on/off). */
esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t panel, bool on_off);
