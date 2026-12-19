#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* RGB565 colors */
#define PF_BLACK   0x0000
#define PF_WHITE   0xFFFF
#define PF_RED     0xF800
#define PF_GREEN   0x07E0
#define PF_BLUE    0x001F
#define PF_YELLOW  0xFFE0
#define PF_CYAN    0x07FF
#define PF_GRAY    0x8410
#define PF_NAVY    0x0010
#define PF_ORANGE  0xE3A3
#define PF_DKGRAY  0x31A6
#define PF_BAR     0x10A2

#define PF_UI_COLS 30   /* 240 / 8 */
#define PF_UI_ROWS 16   /* 135 / 8 */

/** Bring up the LCD (SPI bus, panel, backlight). */
esp_err_t pf_ui_init(void);

void pf_ui_fill(int x, int y, int w, int h, uint16_t color);
void pf_ui_clear(uint16_t color);

/** Change the panel RAM offset at runtime (used by the orientation test). */
void pf_ui_set_gap(int gap_x, int gap_y);

/** Draw text at pixel position with integer scale (1 = 8x8 glyphs). */
void pf_ui_text(int x, int y, int scale, uint16_t fg, uint16_t bg, const char *s);

/** Draw a whole text row (0..PF_UI_COLS chars, rest blank) in one transfer. */
void pf_ui_line(int row, uint16_t fg, uint16_t bg, const char *text);

/** printf into a text row (0..PF_UI_ROWS-1); the rest of the row is cleared. */
void pf_ui_rowf(int row, uint16_t fg, uint16_t bg, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

#ifdef __cplusplus
}
#endif
