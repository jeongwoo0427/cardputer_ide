/*
 * Tutorial 06 - Reading the keyboard (C)
 *
 * What you learn
 *   - key events: a key going down and coming up are two events
 *   - waiting for input with a timeout instead of polling (bsp_keyboard_read)
 *   - modifier keys (Shift, Fn, Ctrl, Alt, Opt) and the arrow keys (Fn + ; , . /)
 *   - moving something on screen with the keys
 *
 * While an app reads the keyboard, every key goes to the app - Esc too. To stop the
 * app, hold G0 for a second (or press Stop in the IDE).
 *
 * Move the square with the arrow keys (Fn + ; , . /) or with w a s d.
 * Type letters to see them at the bottom. Enter ends the app.
 *
 * Tutorial 07 reads the same keyboard straight from its chip, over I2C.
 * Same lesson in Python: tutorials/06_keys_py
 */
#include <stdio.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BG    BSP_RGB565(16, 18, 26)
#define FG    BSP_RGB565(230, 230, 230)
#define BOX   BSP_RGB565(80, 200, 255)
#define SIZE  16

static int x = 112, y = 50;

static void draw_box(uint16_t color)
{
    bsp_display_fill_rect(x, y, SIZE, SIZE, color);
}

int main(void)
{
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(bsp_display_new(NULL, &panel, NULL));
    bsp_display_fill_rect(0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG);
    bsp_display_text(4, 2, "arrows / wasd move, Enter ends", FG, BG, 0);
    draw_box(BOX);

    char typed[34] = "";
    while (1) {
        bsp_key_event_t ev;
        /* wait up to 1 s for a key; ESP_ERR_TIMEOUT if nothing happened */
        if (bsp_keyboard_read(&ev, 1000) != ESP_OK) {
            continue;
        }
        if (!ev.pressed) {
            continue;           /* only react to keys going down */
        }
        if (ev.key == BSP_KEY_ENTER) {
            break;
        }
        int dx = 0, dy = 0;
        switch (ev.key) {
        case BSP_KEY_LEFT:  case 'a': dx = -8; break;
        case BSP_KEY_RIGHT: case 'd': dx = 8;  break;
        case BSP_KEY_UP:    case 'w': dy = -8; break;
        case BSP_KEY_DOWN:  case 's': dy = 8;  break;
        default:
            /* a printable character: add it to the line at the bottom */
            if (ev.key >= ' ' && ev.key < 127 && strlen(typed) < sizeof(typed) - 1) {
                size_t n = strlen(typed);
                typed[n] = (char)ev.key;
                typed[n + 1] = '\0';
                bsp_display_text(4, 120, typed, FG, BG, 0);
            }
            printf("key 0x%03x '%c' mods 0x%02x at row %d, col %d\n", ev.key,
                   ev.key >= ' ' && ev.key < 127 ? ev.key : '?', ev.mods, ev.row, ev.col);
        }
        if (dx || dy) {
            draw_box(BG);                                   /* erase */
            x += dx;
            y += dy;
            if (x < 0) x = 0;
            if (y < 14) y = 14;
            if (x > BSP_LCD_H_RES - SIZE) x = BSP_LCD_H_RES - SIZE;
            if (y > 116 - SIZE) y = 116 - SIZE;
            draw_box(BOX);                                  /* draw at the new place */
        }
    }
    return 0;
}
