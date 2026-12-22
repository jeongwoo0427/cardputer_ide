#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "pf_font.h"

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

#define PF_RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

#define PF_UI_W    240
#define PF_UI_H    135
#define PF_UI_COLS 30   /* 240 / 8  (pf_font_s) */
#define PF_UI_ROWS 11   /* 135 / 12 (pf_font_s), 3 px left at the bottom */
#define PF_UI_ROW_H 12

/* ---- mirror for the WebIDE's Screen view: a copy of the screen while it is on ----
 * format 1 = RGB565 big-endian, 2 = RGB332, 0 = off. Rows remember a change counter. */
bool pf_ui_mirror_start(void);              /* false: not enough memory */
void pf_ui_mirror_stop(void);
int pf_ui_mirror_format(void);
uint32_t pf_ui_mirror_seq(void);
/** The next run of rows changed after `since` from row y on: its first row and *n; -1 = none. */
int pf_ui_mirror_rows(uint32_t since, int y, int *n);
const void *pf_ui_mirror_data(void);

/** Bring up the LCD (SPI bus, panel, backlight). */
esp_err_t pf_ui_init(void);

void pf_ui_fill(int x, int y, int w, int h, uint16_t color);
void pf_ui_clear(uint16_t color);

/** Panel off + sleep (before deep sleep). */
void pf_ui_display_off(void);

/** Change the panel RAM offset at runtime (used by the orientation test). */
void pf_ui_set_gap(int gap_x, int gap_y);

/** Draw text at pixel position with integer scale (1 = 8x8 glyphs). */
void pf_ui_text(int x, int y, int scale, uint16_t fg, uint16_t bg, const char *s);

/** Draw a whole text row (0..PF_UI_COLS chars, rest blank) in one transfer.
 *  Rows are PF_UI_ROW_H pixels, anti-aliased pf_font_s. */
void pf_ui_line(int row, uint16_t fg, uint16_t bg, const char *text);

/** Anti-aliased text at a pixel position (background filled per glyph). */
void pf_ui_text_aa(int x, int y, const pf_font_t *f, uint16_t fg, uint16_t bg, const char *s);

/** Same, centred horizontally on the screen inside a band cleared to bg. */
void pf_ui_text_center(int y, const pf_font_t *f, uint16_t fg, uint16_t bg, const char *s);

/**
 * Render a horizontal band [y, y+h) with a callback, in chunks: draw() fills
 * `buf` (PF_UI_W x lines pixels, RGB565 big-endian as the panel wants) for
 * screen rows y0..y0+lines-1. Used for animation frames.
 */
/** Apps: pixels [x0,x1) x [y0,y1) as the panel takes them (RGB565, high byte first),
 *  like esp_lcd_panel_draw_bitmap. px may be any memory. */
void pf_ui_draw_raw(int x0, int y0, int x1, int y1, const void *px);

typedef void (*pf_ui_draw_fn)(uint16_t *buf, int y0, int lines, void *ctx);
void pf_ui_render(int y, int h, pf_ui_draw_fn draw, void *ctx);

/** RGB565 -> the byte order pf_ui_render buffers use. */
static inline uint16_t pf_ui_px(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

/** Blend two RGB565 colours, a = 0..15 (0 = bg, 15 = fg). */
uint16_t pf_ui_blend(uint16_t bg, uint16_t fg, int a);

/** printf into a text row (0..PF_UI_ROWS-1); the rest of the row is cleared. */
void pf_ui_rowf(int row, uint16_t fg, uint16_t bg, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

#ifdef __cplusplus
}
#endif
