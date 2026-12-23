/*
 * pf_py_dev.h on top of pf_appapi (target only: needs ESP-IDF headers).
 */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "pf_appapi.h"
#include "pf_py_dev.h"

void pf_py_lcd_fill(int x, int y, int w, int h, int c) { pf_appapi_lcd_fill(x, y, w, h, (uint16_t)c); }
void pf_py_lcd_text(int x, int y, const char *s, int fg, int bg, int font)
{
    pf_appapi_lcd_text(x, y, s, (uint16_t)fg, (uint16_t)bg, font);
}

int pf_py_lcd_blit(int x, int y, int w, int h, const uint8_t *buf)
{
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > PF_APP_LCD_W || y + h > PF_APP_LCD_H) {
        return ESP_ERR_INVALID_ARG;
    }
    /* framebuf keeps RGB565 low byte first; the panel wants high byte first */
    const size_t tmp_size = PF_APP_LCD_W * 8 * 2;
    uint8_t *tmp = malloc(tmp_size);
    if (!tmp) {
        return ESP_ERR_NO_MEM;
    }
    int rows = (int)(tmp_size / 2) / w;
    for (int r = 0; r < h; r += rows) {
        int n = h - r < rows ? h - r : rows;
        const uint8_t *src = buf + (size_t)r * w * 2;
        for (int i = 0; i < w * n; i++) {
            tmp[2 * i] = src[2 * i + 1];
            tmp[2 * i + 1] = src[2 * i];
        }
        esp_err_t err = pf_appapi_lcd_draw(x, y + r, x + w, y + r + n, tmp);
        if (err != ESP_OK) {
            free(tmp);
            return err;
        }
    }
    free(tmp);
    return ESP_OK;
}

void pf_py_lcd_brightness(int pct) { pf_appapi_brightness(pct); }
int pf_py_ledc_timer(int timer, int bits, uint32_t hz) { return pf_appapi_ledc_timer(timer, bits, hz); }
int pf_py_ledc_channel(int ch, int gpio, int timer, uint32_t duty) { return pf_appapi_ledc_channel(ch, gpio, timer, duty, 0); }
int pf_py_ledc_duty(int ch, uint32_t duty)
{
    esp_err_t err = pf_appapi_ledc_set_duty(ch, duty);
    return err == ESP_OK ? pf_appapi_ledc_update_duty(ch) : err;
}
int pf_py_ledc_set_freq(int timer, uint32_t hz) { return pf_appapi_ledc_set_freq(timer, hz); }
int pf_py_ledc_stop(int ch) { return pf_appapi_ledc_stop(ch, 0); }
int pf_py_adc_read(int ch, int atten, int *raw) { return pf_appapi_adc_read(ch, atten, raw); }
int pf_py_adc_mv(int ch, int atten, int raw, int *mv) { return pf_appapi_adc_to_mv(ch, atten, raw, mv); }
int pf_py_i2c_bus(int sda, int scl, uint32_t hz) { return pf_appapi_i2c_bus(sda, scl, hz); }
int pf_py_i2c_add(int bus, int addr, uint32_t hz) { return pf_appapi_i2c_add(bus, (uint16_t)addr, hz); }
int pf_py_i2c_xfer(int dev, const uint8_t *w, size_t wl, uint8_t *r, size_t rl)
{
    return pf_appapi_i2c_xfer(dev, w, wl, r, rl, 1000);
}
int pf_py_i2c_probe(int bus, int addr) { return pf_appapi_i2c_probe(bus, (uint16_t)addr, 50); }
void pf_py_kbd_raw(void) { pf_appapi_kbd_raw(); }

bool pf_py_key(int timeout_ms, int *key, int *mods, int *row, int *col, bool *pressed)
{
    pf_key_t k;
    int waited = 0;
    while (!pf_appapi_key(&k, timeout_ms - waited > 20 ? 20 : timeout_ms - waited)) {
        waited += 20;
        if (waited >= timeout_ms || pf_py_stopping()) {
            return false;
        }
    }
    *key = k.key;
    *mods = k.mods;
    *row = k.row;
    *col = k.col;
    *pressed = k.pressed;
    return true;
}

int pf_py_audio_open(bool tx, uint32_t rate, int channels) { return pf_appapi_audio_open(tx, rate, channels); }

int pf_py_audio_io(bool tx, uint8_t *buf, size_t len, size_t *done)
{
    *done = 0;
    while (*done < len && !pf_py_stopping()) {
        size_t n = 0;
        esp_err_t err = tx ? pf_appapi_audio_write(buf + *done, len - *done, &n, 100)
                           : pf_appapi_audio_read(buf + *done, len - *done, &n, 100);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {
            return err;
        }
        *done += n;
    }
    return ESP_OK;
}

int pf_py_audio_volume(int pct) { return pf_appapi_audio_volume(pct); }
int pf_py_audio_master(void) { return pf_appapi_audio_master(); }
int pf_py_audio_gain(int db) { return pf_appapi_audio_gain(db); }
void pf_py_audio_close(bool tx) { pf_appapi_audio_close(tx); }
int pf_py_imu_init(void) { return pf_appapi_imu_init(); }

/* ---- HTTP ---- */
int pf_py_http_new(const char *url, int method, int timeout_ms) { return pf_app_http_new(url, method, timeout_ms); }
int pf_py_http_header(int id, const char *k, const char *v) { return pf_app_http_set_header(id, k, v); }
int pf_py_http_open(int id, int write_len) { return pf_app_http_open(id, write_len); }
int pf_py_http_write(int id, const void *buf, int len) { return pf_app_http_write(id, buf, len); }
long long pf_py_http_fetch(int id) { return pf_app_http_fetch_headers(id); }
int pf_py_http_read(int id, void *buf, int len) { return pf_app_http_read(id, buf, len); }
int pf_py_http_status(int id) { return pf_app_http_status(id); }
int pf_py_http_redirect(int id) { return pf_app_http_redirect(id); }
int pf_py_http_close(int id) { return pf_app_http_close(id); }
void pf_py_http_cleanup(int id) { pf_app_http_cleanup(id); }

int pf_py_strip_new(int gpio, int n, int bpp, int order) { return pf_app_strip_new(gpio, n, bpp, order); }
int pf_py_strip_set(int id, int i, int r, int g, int b, int w) { return pf_app_strip_set(id, i, r, g, b, w); }
int pf_py_strip_get(int id, int i, uint8_t rgbw[4]) { return pf_app_strip_get(id, i, rgbw); }
int pf_py_strip_refresh(int id) { return pf_app_strip_refresh(id); }
int pf_py_strip_del(int id) { return pf_app_strip_del(id); }
int pf_py_ir_send_nec(int addr, int cmd) { return pf_app_ir_send_nec((uint16_t)addr, (uint8_t)cmd); }
int pf_py_ir_send_raw(const uint16_t *us, int count, int carrier_hz) { return pf_app_ir_send_raw(us, count, carrier_hz); }
int pf_py_ir_rx_start(int gpio) { return pf_app_ir_rx_start(gpio); }
int pf_py_ir_rx_raw(uint16_t *out, int max, int timeout_ms) { return pf_app_ir_rx_raw(out, max, timeout_ms); }
int pf_py_ir_rx_nec(uint16_t *addr, uint8_t *cmd, int timeout_ms) { return pf_app_ir_rx_nec(addr, cmd, timeout_ms); }
void pf_py_ir_rx_stop(void) { pf_app_ir_rx_stop(); }
