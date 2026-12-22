#pragma once
#include <stdint.h>

/* Anti-aliased bitmap font: 4 bits per pixel (0 = background .. 15 = ink),
 * two pixels per byte, high nibble first, glyphs 0x20..0x7E. */
typedef struct {
    uint8_t w, h;
    const uint8_t *data;   /* 95 glyphs of w*h/2 bytes */
} pf_font_t;

extern const pf_font_t pf_font_s;   /* 8x12: all text rows */
extern const pf_font_t pf_font_l;   /* 12x20 bold: big labels */
extern const pf_font_t pf_font_xs;  /* 6x10: terminal text (Python REPL, 40 columns) */
