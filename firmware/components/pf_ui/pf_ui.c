/*
 * Platform-internal LCD text UI.
 * This is platform plumbing, not lesson material: lessons drive the ST7789
 * themselves after claiming the LCD.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_heap_caps.h"
#include "esp_check.h"
#include "esp_log.h"
#include "board_pins.h"
#include "pf_ui.h"

static const char *TAG = "pf_ui";

extern const uint8_t pf_font8x8[95][8];

/* Kconfig leaves "n" booleans undefined; turn them into 0/1. */
#ifdef CONFIG_PF_LCD_SWAP_XY
#define LCD_SWAP_XY 1
#else
#define LCD_SWAP_XY 0
#endif
#ifdef CONFIG_PF_LCD_MIRROR_X
#define LCD_MIRROR_X 1
#else
#define LCD_MIRROR_X 0
#endif
#ifdef CONFIG_PF_LCD_MIRROR_Y
#define LCD_MIRROR_Y 1
#else
#define LCD_MIRROR_Y 0
#endif
#ifdef CONFIG_PF_LCD_INVERT
#define LCD_INVERT 1
#else
#define LCD_INVERT 0
#endif

#define BUF_LINES 16
#define BUF_PIXELS (BOARD_LCD_WIDTH * BUF_LINES)

static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_buf;              /* DMA-capable pixel buffer */
static SemaphoreHandle_t s_done;     /* given when a color transfer finishes */

/* The panel expects RGB565 big-endian; the CPU is little-endian. */
static inline uint16_t be16(uint16_t c)
{
    return (uint16_t)((c >> 8) | (c << 8));
}

static bool on_color_done(esp_lcd_panel_io_handle_t io,
                          esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    return woken == pdTRUE;
}

/* Send a block and wait until DMA is done, so s_buf can be reused. */
static void blit(int x, int y, int w, int h)
{
    esp_lcd_panel_draw_bitmap(s_panel, x, y, x + w, y + h, s_buf);
    xSemaphoreTake(s_done, portMAX_DELAY);
}

esp_err_t pf_ui_init(void)
{
    s_done = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_done, ESP_ERR_NO_MEM, TAG, "semaphore");

    s_buf = heap_caps_malloc(BUF_PIXELS * sizeof(uint16_t), MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(s_buf, ESP_ERR_NO_MEM, TAG, "dma buffer");

    spi_bus_config_t bus = {
        .mosi_io_num = BOARD_LCD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_LCD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BUF_PIXELS * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(BOARD_LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO),
                        TAG, "spi bus");

    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = BOARD_LCD_CS,
        .dc_gpio_num = BOARD_LCD_DC,
        .spi_mode = 0,
        .pclk_hz = CONFIG_PF_LCD_PCLK_MHZ * 1000 * 1000,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_color_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BOARD_LCD_SPI_HOST,
                                                 &io_cfg, &io),
                        TAG, "panel io");

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BOARD_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel), TAG, "panel");

    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_invert_color(s_panel, LCD_INVERT);
    esp_lcd_panel_swap_xy(s_panel, LCD_SWAP_XY);
    esp_lcd_panel_mirror(s_panel, LCD_MIRROR_X, LCD_MIRROR_Y);
    /* blank the whole controller RAM (320x240) first: whatever sits outside the
     * 240x135 window then shows black, never random pixels, at the edges */
    esp_lcd_panel_set_gap(s_panel, 0, 0);
    pf_ui_fill(0, 0, 320, 240, PF_BLACK);
    esp_lcd_panel_set_gap(s_panel, CONFIG_PF_LCD_GAP_X, CONFIG_PF_LCD_GAP_Y);

    pf_ui_clear(PF_BLACK);
    esp_lcd_panel_disp_on_off(s_panel, true);

    gpio_config_t bl = {
        .pin_bit_mask = 1ULL << BOARD_LCD_BL,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&bl);
    gpio_set_level(BOARD_LCD_BL, 1);

    ESP_LOGI(TAG, "lcd ready: swap=%d mirror=%d/%d gap=%d,%d invert=%d",
             LCD_SWAP_XY, LCD_MIRROR_X, LCD_MIRROR_Y,
             CONFIG_PF_LCD_GAP_X, CONFIG_PF_LCD_GAP_Y, LCD_INVERT);
    return ESP_OK;
}

void pf_ui_fill(int x, int y, int w, int h, uint16_t color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    int lines = BUF_PIXELS / w;
    if (lines > h) {
        lines = h;
    }
    uint16_t c = be16(color);
    for (int i = 0; i < w * lines; i++) {
        s_buf[i] = c;
    }
    for (int row = 0; row < h; row += lines) {
        int n = (h - row < lines) ? h - row : lines;
        blit(x, y + row, w, n);
    }
}

void pf_ui_display_off(void)
{
    if (s_panel) {
        esp_lcd_panel_disp_on_off(s_panel, false);
        esp_lcd_panel_disp_sleep(s_panel, true);
    }
}

void pf_ui_clear(uint16_t color)
{
    pf_ui_fill(0, 0, BOARD_LCD_WIDTH, BOARD_LCD_HEIGHT, color);
}

void pf_ui_set_gap(int gap_x, int gap_y)
{
    /* Blank the whole 320x240 controller RAM first, so pixels left over from
     * a previous offset can't show up at the edges and fool the eye. */
    esp_lcd_panel_set_gap(s_panel, 0, 0);
    pf_ui_fill(0, 0, 320, 240, PF_BLACK);
    esp_lcd_panel_set_gap(s_panel, gap_x, gap_y);
    ESP_LOGI(TAG, "gap set to %d,%d", gap_x, gap_y);
}

static void draw_glyph(int x, int y, int scale, uint16_t fg, uint16_t bg, char ch)
{
    if (ch < 0x20 || ch > 0x7E) {
        ch = '?';
    }
    const uint8_t *g = pf_font8x8[ch - 0x20];
    int size = 8 * scale;
    uint16_t f = be16(fg), b = be16(bg);

    for (int py = 0; py < size; py++) {
        uint8_t bits = g[py / scale];
        for (int px = 0; px < size; px++) {
            s_buf[py * size + px] = (bits >> (px / scale)) & 1 ? f : b;
        }
    }
    blit(x, y, size, size);
}

void pf_ui_text(int x, int y, int scale, uint16_t fg, uint16_t bg, const char *s)
{
    /* glyph must fit the DMA buffer: (8*scale)^2 <= BUF_PIXELS */
    if (scale < 1) {
        scale = 1;
    } else if (scale > 4) {
        scale = 4;
    }
    int step = 8 * scale;
    for (; *s; s++) {
        if (x + step > BOARD_LCD_WIDTH || y + step > BOARD_LCD_HEIGHT) {
            break;
        }
        draw_glyph(x, y, scale, fg, bg, *s);
        x += step;
    }
}

uint16_t pf_ui_blend(uint16_t bg, uint16_t fg, int a)
{
    int rb = (bg >> 11) & 31, gb = (bg >> 5) & 63, bb = bg & 31;
    int rf = (fg >> 11) & 31, gf = (fg >> 5) & 63, bf = fg & 31;
    int r = rb + (rf - rb) * a / 15, g = gb + (gf - gb) * a / 15, b = bb + (bf - bb) * a / 15;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* 16-step palette fg/bg -> panel byte order */
static void make_pal(uint16_t pal[16], uint16_t fg, uint16_t bg)
{
    for (int i = 0; i < 16; i++) {
        pal[i] = be16(pf_ui_blend(bg, fg, i));
    }
}

/* Draw glyph ch of font f into dst (row stride `stride` pixels). */
static void put_glyph(uint16_t *dst, int stride, const pf_font_t *f, char ch, const uint16_t pal[16])
{
    if (ch < 0x20 || ch > 0x7E) {
        ch = ch ? '?' : ' ';
    }
    const uint8_t *g = f->data + (ch - 0x20) * (f->w * f->h / 2);
    for (int y = 0; y < f->h; y++) {
        uint16_t *d = dst + y * stride;
        for (int x = 0; x < f->w; x += 2) {
            uint8_t b = *g++;
            d[x] = pal[b >> 4];
            d[x + 1] = pal[b & 15];
        }
    }
}

void pf_ui_line(int row, uint16_t fg, uint16_t bg, const char *text)
{
    /* one full 240 x 12 row into the DMA buffer, sent once */
    const int w = BOARD_LCD_WIDTH;
    const pf_font_t *f = &pf_font_s;
    uint16_t pal[16];
    make_pal(pal, fg, bg);
    for (int col = 0; col < PF_UI_COLS; col++) {
        char ch = *text ? *text++ : ' ';
        put_glyph(s_buf + col * f->w, w, f, ch, pal);
    }
    blit(0, row * PF_UI_ROW_H, w, PF_UI_ROW_H);
}

void pf_ui_text_aa(int x, int y, const pf_font_t *f, uint16_t fg, uint16_t bg, const char *s)
{
    uint16_t pal[16];
    make_pal(pal, fg, bg);
    int n = 0;
    for (const char *c = s; *c && x + (n + 1) * f->w <= BOARD_LCD_WIDTH; c++) {
        n++;
    }
    if (n == 0 || y < 0 || y + f->h > BOARD_LCD_HEIGHT || n * f->w * f->h > BUF_PIXELS) {
        return;
    }
    for (int i = 0; i < n; i++) {
        put_glyph(s_buf + i * f->w, n * f->w, f, s[i], pal);
    }
    blit(x, y, n * f->w, f->h);
}

void pf_ui_text_center(int y, const pf_font_t *f, uint16_t fg, uint16_t bg, const char *s)
{
    int n = (int)strlen(s);
    if (n > BOARD_LCD_WIDTH / f->w) {
        n = BOARD_LCD_WIDTH / f->w;
    }
    int x = (BOARD_LCD_WIDTH - n * f->w) / 2;
    pf_ui_fill(0, y, x, f->h, bg);
    pf_ui_fill(x + n * f->w, y, BOARD_LCD_WIDTH - x - n * f->w, f->h, bg);
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%.*s", n, s);
    pf_ui_text_aa(x, y, f, fg, bg, tmp);
}

void pf_ui_draw_raw(int x0, int y0, int x1, int y1, const void *px)
{
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0 || w > BOARD_LCD_WIDTH || !s_panel) {
        return;
    }
    /* the app's buffer is not DMA memory: copy it through s_buf a band at a time */
    const int rows = BUF_PIXELS / w;
    const uint8_t *src = px;
    for (int y = 0; y < h; y += rows) {
        int n = h - y < rows ? h - y : rows;
        memcpy(s_buf, src, (size_t)w * n * 2);
        blit(x0, y0 + y, w, n);
        src += (size_t)w * n * 2;
    }
}

void pf_ui_render(int y, int h, pf_ui_draw_fn draw, void *ctx)
{
    for (int row = 0; row < h; row += BUF_LINES) {
        int n = h - row < BUF_LINES ? h - row : BUF_LINES;
        draw(s_buf, y + row, n, ctx);
        blit(0, y + row, BOARD_LCD_WIDTH, n);
    }
}

void pf_ui_rowf(int row, uint16_t fg, uint16_t bg, const char *fmt, ...)
{
    char line[PF_UI_COLS + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    pf_ui_line(row, fg, bg, line);
}
