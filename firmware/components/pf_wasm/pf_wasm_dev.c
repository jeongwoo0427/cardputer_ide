/*
 * The device API for C apps: ESP-IDF / esp-bsp names (sdk/c/include) on top of
 * pf_appapi, which does the checks and gives everything back when the app ends.
 *
 * Handles an app gets are small tagged numbers, never native pointers; struct
 * arguments are read from app memory at their wasm32 offsets (the SDK headers keep
 * the ESP-IDF field order, so the offsets below match them).
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"
#include "wasm_export.h"
#include "pf_appapi.h"
#include "pf_board.h"
#include "pf_crumb.h"
#include "pf_wasm_priv.h"

#define CRUMB(name) pf_crumb_set("wasm:" name)

/* handle tags */
#define H_PANEL  0x10001u
#define H_IO     0x10002u
#define H_ADC    0x20001u
#define H_CALI   0x30000u     /* | ch << 4 | atten, + 1 */
#define H_BUS    0x40000u     /* | bus id */
#define H_DEV    0x50000u     /* | device id */
#define H_SPK    0x60001u
#define H_MIC    0x60002u

#define ESP_CODEC_DEV_OK           0
#define ESP_CODEC_DEV_DRV_ERR     -1
#define ESP_CODEC_DEV_INVALID_ARG -2
#define ESP_CODEC_DEV_WRONG_STATE -6

static uint32_t rd32(const uint8_t *p, int off)
{
    uint32_t v;
    memcpy(&v, p + off, 4);
    return v;
}

static bool put32(wasm_exec_env_t env, uint32_t off, uint32_t v)
{
    uint8_t *p = pf_wasm_app_ptr(env, off, 4);
    if (!p) {
        return false;
    }
    memcpy(p, &v, 4);
    return true;
}

/* ================= display ================= */

/* esp_err_t bsp_display_new(const bsp_display_config_t *config, esp_lcd_panel_handle_t *ret_panel,
 *                           esp_lcd_panel_io_handle_t *ret_io) */
static int32_t w_bsp_display_new(wasm_exec_env_t env, uint32_t cfg, uint32_t ret_panel, uint32_t ret_io)
{
    CRUMB("bsp_display_new");
    if (!ret_panel || !put32(env, ret_panel, H_PANEL)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ret_io && !put32(env, ret_io, H_IO)) {
        return ESP_ERR_INVALID_ARG;
    }
    pf_appapi_display_claim();
    return ESP_OK;
}

static int32_t w_esp_lcd_panel_draw_bitmap(wasm_exec_env_t env, uint32_t panel, int32_t x0, int32_t y0,
                                           int32_t x1, int32_t y1, uint32_t data)
{
    CRUMB("esp_lcd_panel_draw_bitmap");
    if (panel != H_PANEL || x1 <= x0 || y1 <= y0 || x0 < 0 || y0 < 0 || x1 > PF_APP_LCD_W || y1 > PF_APP_LCD_H) {
        return ESP_ERR_INVALID_ARG;
    }
    const void *px = pf_wasm_app_ptr(env, data, (uint32_t)((x1 - x0) * (y1 - y0) * 2));
    if (!px) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_lcd_draw(x0, y0, x1, y1, px);
}

static int32_t w_esp_lcd_panel_disp_on_off(wasm_exec_env_t env, uint32_t panel, int32_t on)
{
    CRUMB("esp_lcd_panel_disp_on_off");
    if (panel != H_PANEL) {
        return ESP_ERR_INVALID_ARG;
    }
    pf_appapi_brightness(on ? 100 : 0);
    return ESP_OK;
}

static int32_t w_bsp_display_brightness_set(wasm_exec_env_t env, int32_t pct)
{
    CRUMB("bsp_display_brightness_set");
    pf_appapi_brightness(pct);
    return ESP_OK;
}

static int32_t w_bsp_display_backlight_on(wasm_exec_env_t env)
{
    pf_appapi_display_claim();
    pf_power_app_brightness(-1);
    return ESP_OK;
}

static int32_t w_bsp_display_backlight_off(wasm_exec_env_t env)
{
    pf_appapi_brightness(0);
    return ESP_OK;
}

static int32_t w_bsp_display_fill_rect(wasm_exec_env_t env, int32_t x, int32_t y, int32_t w, int32_t h, int32_t c)
{
    CRUMB("bsp_display_fill_rect");
    pf_appapi_lcd_fill(x, y, w, h, (uint16_t)c);
    return ESP_OK;
}

static int32_t w_bsp_display_text(wasm_exec_env_t env, int32_t x, int32_t y, const char *s, int32_t fg, int32_t bg,
                                  int32_t font)
{
    CRUMB("bsp_display_text");
    pf_appapi_lcd_text(x, y, s, (uint16_t)fg, (uint16_t)bg, font);
    return ESP_OK;
}

/* ================= LEDC ================= */

/* ledc_timer_config_t: 0 speed_mode, 4 duty_resolution, 8 timer_num, 12 freq_hz, 16 clk_cfg, 20 deconfigure */
static int32_t w_ledc_timer_config(wasm_exec_env_t env, uint32_t cfg)
{
    CRUMB("ledc_timer_config");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 24);
    if (!p || rd32(p, 0) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_ledc_timer((int)rd32(p, 8), (int)rd32(p, 4), rd32(p, 12));
}

/* ledc_channel_config_t: 0 gpio_num, 4 speed_mode, 8 channel, 12 intr_type, 16 timer_sel, 20 duty, 24 hpoint */
static int32_t w_ledc_channel_config(wasm_exec_env_t env, uint32_t cfg)
{
    CRUMB("ledc_channel_config");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 36);
    if (!p || rd32(p, 4) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_ledc_channel((int)rd32(p, 8), (int)rd32(p, 0), (int)rd32(p, 16), rd32(p, 20), (int)rd32(p, 24));
}

static int32_t w_ledc_set_duty(wasm_exec_env_t env, int32_t mode, int32_t ch, uint32_t duty)
{
    return mode ? ESP_ERR_INVALID_ARG : pf_appapi_ledc_set_duty(ch, duty);
}

static int32_t w_ledc_update_duty(wasm_exec_env_t env, int32_t mode, int32_t ch)
{
    return mode ? ESP_ERR_INVALID_ARG : pf_appapi_ledc_update_duty(ch);
}

static uint32_t w_ledc_get_duty(wasm_exec_env_t env, int32_t mode, int32_t ch)
{
    return mode ? 0 : pf_appapi_ledc_get_duty(ch);
}

static int32_t w_ledc_set_freq(wasm_exec_env_t env, int32_t mode, int32_t timer, uint32_t hz)
{
    return mode ? ESP_ERR_INVALID_ARG : pf_appapi_ledc_set_freq(timer, hz);
}

static int32_t w_ledc_stop(wasm_exec_env_t env, int32_t mode, int32_t ch, uint32_t idle)
{
    return mode ? ESP_ERR_INVALID_ARG : pf_appapi_ledc_stop(ch, (int)idle);
}

/* ================= ADC ================= */

static int s_atten[10] = {3, 3, 3, 3, 3, 3, 3, 3, 3, 3};     /* ADC_ATTEN_DB_12 until configured */

/* adc_oneshot_unit_init_cfg_t: 0 unit_id, 4 clk_src, 8 ulp_mode */
static int32_t w_adc_oneshot_new_unit(wasm_exec_env_t env, uint32_t cfg, uint32_t ret)
{
    CRUMB("adc_oneshot_new_unit");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 12);
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    if (rd32(p, 0) != 0) {
        ESP_LOGE("app", "adc_oneshot_new_unit: only ADC_UNIT_1 (ADC2 is used by Wi-Fi)");
        return ESP_ERR_NOT_SUPPORTED;
    }
    for (int i = 0; i < 10; i++) {
        s_atten[i] = 3;
    }
    return put32(env, ret, H_ADC) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

/* adc_oneshot_chan_cfg_t: 0 atten, 4 bitwidth */
static int32_t w_adc_oneshot_config_channel(wasm_exec_env_t env, uint32_t h, int32_t ch, uint32_t cfg)
{
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 8);
    if (h != H_ADC || !p || ch < 0 || ch > 9 || rd32(p, 0) > 3) {
        return ESP_ERR_INVALID_ARG;
    }
    s_atten[ch] = (int)rd32(p, 0);
    return ESP_OK;
}

static int32_t w_adc_oneshot_read(wasm_exec_env_t env, uint32_t h, int32_t ch, uint32_t out)
{
    CRUMB("adc_oneshot_read");
    if (h != H_ADC || ch < 0 || ch > 9) {
        return ESP_ERR_INVALID_ARG;
    }
    int raw = 0;
    esp_err_t err = pf_appapi_adc_read(ch, s_atten[ch], &raw);
    if (err == ESP_OK && !put32(env, out, (uint32_t)raw)) {
        return ESP_ERR_INVALID_ARG;
    }
    return err;
}

static int32_t w_adc_oneshot_del_unit(wasm_exec_env_t env, uint32_t h)
{
    return h == H_ADC ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static int32_t w_adc_oneshot_io_to_channel(wasm_exec_env_t env, int32_t io, uint32_t unit, uint32_t ch)
{
    if (io < 1 || io > 10) {
        return ESP_ERR_NOT_FOUND;                    /* ADC1 is GPIO1-10 on the ESP32-S3 */
    }
    return put32(env, unit, 0) && put32(env, ch, (uint32_t)(io - 1)) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

/* adc_cali_curve_fitting_config_t: 0 unit_id, 4 chan, 8 atten, 12 bitwidth */
static int32_t w_adc_cali_create_scheme_curve_fitting(wasm_exec_env_t env, uint32_t cfg, uint32_t ret)
{
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 16);
    if (!p || rd32(p, 0) != 0 || rd32(p, 4) > 9 || rd32(p, 8) > 3) {
        return ESP_ERR_INVALID_ARG;
    }
    return put32(env, ret, H_CALI | (rd32(p, 4) << 4) | rd32(p, 8)) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static int32_t w_adc_cali_raw_to_voltage(wasm_exec_env_t env, uint32_t h, int32_t raw, uint32_t out)
{
    if ((h & 0xFFFF0000u) != H_CALI) {
        return ESP_ERR_INVALID_ARG;
    }
    int mv = 0;
    esp_err_t err = pf_appapi_adc_to_mv((int)((h >> 4) & 0x0F), (int)(h & 0x0F), raw, &mv);
    if (err == ESP_OK && !put32(env, out, (uint32_t)mv)) {
        return ESP_ERR_INVALID_ARG;
    }
    return err;
}

static int32_t w_adc_cali_delete_scheme_curve_fitting(wasm_exec_env_t env, uint32_t h)
{
    return (h & 0xFFFF0000u) == H_CALI ? ESP_OK : ESP_ERR_INVALID_ARG;
}

/* ================= I2C ================= */

static int32_t w_bsp_i2c_init(wasm_exec_env_t env)
{
    return pf_appapi_i2c_bus(8, 9, 400000) ? ESP_OK : ESP_FAIL;
}

static uint32_t w_bsp_i2c_get_handle(wasm_exec_env_t env)
{
    return pf_appapi_i2c_bus(8, 9, 400000) ? (H_BUS | PF_APP_BUS_INTERNAL) : 0;
}

/* i2c_master_bus_config_t: 0 i2c_port, 4 sda, 8 scl, 12 clk_source, 16 glitch, 20 intr_priority,
 * 24 trans_queue_depth, 28 flags */
static int32_t w_i2c_new_master_bus(wasm_exec_env_t env, uint32_t cfg, uint32_t ret)
{
    CRUMB("i2c_new_master_bus");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 32);
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    int bus = pf_appapi_i2c_bus((int)rd32(p, 4), (int)rd32(p, 8), 0);
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    return put32(env, ret, H_BUS | (uint32_t)bus) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static int32_t w_i2c_del_master_bus(wasm_exec_env_t env, uint32_t h)
{
    if ((h & 0xFFFF0000u) != H_BUS) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_i2c_bus_del((int)(h & 0xFFFF));
}

/* i2c_device_config_t: 0 dev_addr_length, 4 device_address (u16), 8 scl_speed_hz, 12 scl_wait_us, 16 flags */
static int32_t w_i2c_master_bus_add_device(wasm_exec_env_t env, uint32_t bus, uint32_t cfg, uint32_t ret)
{
    CRUMB("i2c_master_bus_add_device");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 20);
    if (!p || (bus & 0xFFFF0000u) != H_BUS || rd32(p, 0) != 0) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t addr;
    memcpy(&addr, p + 4, 2);
    int dev = pf_appapi_i2c_add((int)(bus & 0xFFFF), addr, rd32(p, 8));
    if (!dev) {
        return ESP_FAIL;
    }
    return put32(env, ret, H_DEV | (uint32_t)dev) ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static int32_t w_i2c_master_bus_rm_device(wasm_exec_env_t env, uint32_t dev)
{
    if ((dev & 0xFFFF0000u) != H_DEV) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_i2c_rm((int)(dev & 0xFFFF));
}

static int32_t xfer(wasm_exec_env_t env, uint32_t dev, uint32_t w, uint32_t wl, uint32_t r, uint32_t rl, int32_t to)
{
    if ((dev & 0xFFFF0000u) != H_DEV || wl > 4096 || rl > 4096) {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t *wp = wl ? pf_wasm_app_ptr(env, w, wl) : NULL;
    uint8_t *rp = rl ? pf_wasm_app_ptr(env, r, rl) : NULL;
    if ((wl && !wp) || (rl && !rp)) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_i2c_xfer((int)(dev & 0xFFFF), wp, wl, rp, rl, to);
}

static int32_t w_i2c_master_transmit(wasm_exec_env_t env, uint32_t dev, uint32_t w, uint32_t wl, int32_t to)
{
    CRUMB("i2c_master_transmit");
    return xfer(env, dev, w, wl, 0, 0, to);
}

static int32_t w_i2c_master_receive(wasm_exec_env_t env, uint32_t dev, uint32_t r, uint32_t rl, int32_t to)
{
    CRUMB("i2c_master_receive");
    return xfer(env, dev, 0, 0, r, rl, to);
}

static int32_t w_i2c_master_transmit_receive(wasm_exec_env_t env, uint32_t dev, uint32_t w, uint32_t wl, uint32_t r,
                                             uint32_t rl, int32_t to)
{
    CRUMB("i2c_master_transmit_receive");
    return xfer(env, dev, w, wl, r, rl, to);
}

static int32_t w_i2c_master_probe(wasm_exec_env_t env, uint32_t bus, int32_t addr, int32_t to)
{
    if ((bus & 0xFFFF0000u) != H_BUS) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_appapi_i2c_probe((int)(bus & 0xFFFF), (uint16_t)addr, to);
}

/* ================= keyboard ================= */

static int32_t w_bsp_keyboard_init(wasm_exec_env_t env)
{
    pf_appapi_kbd_raw();
    return ESP_OK;
}

/* bsp_key_event_t: 0 key (u16), 2 mods, 3 row, 4 col, 5 pressed */
static int32_t w_bsp_keyboard_read(wasm_exec_env_t env, uint32_t ev, uint32_t timeout_ms)
{
    CRUMB("bsp_keyboard_read");
    uint8_t *p = pf_wasm_app_ptr(env, ev, 6);
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    pf_key_t k;
    uint32_t waited = 0;
    /* in slices, so G0 / the IDE's Stop end a long wait */
    while (!pf_appapi_key(&k, timeout_ms - waited > 20 ? 20 : (int)(timeout_ms - waited))) {
        waited += 20;
        if (waited >= timeout_ms || pf_wasm_stopping()) {
            return ESP_ERR_TIMEOUT;
        }
    }
    memcpy(p, &k.key, 2);
    p[2] = k.mods;
    p[3] = k.row;
    p[4] = k.col;
    p[5] = k.pressed;
    return ESP_OK;
}

/* ================= audio ================= */

static int32_t w_bsp_audio_volume(wasm_exec_env_t env)
{
    return pf_appapi_audio_master();
}

static uint32_t w_bsp_audio_codec_speaker_init(wasm_exec_env_t env)
{
    return H_SPK;
}

static uint32_t w_bsp_audio_codec_microphone_init(wasm_exec_env_t env)
{
    return H_MIC;
}

static bool codec_ok(uint32_t h)
{
    return h == H_SPK || h == H_MIC;
}

/* esp_codec_dev_sample_info_t: 0 bits (u8), 1 channel (u8), 2 channel_mask (u16), 4 sample_rate, 8 mclk_multiple */
static int32_t w_esp_codec_dev_open(wasm_exec_env_t env, uint32_t h, uint32_t fs)
{
    CRUMB("esp_codec_dev_open");
    const uint8_t *p = pf_wasm_app_ptr(env, fs, 12);
    if (!codec_ok(h) || !p) {
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    if (p[0] != 16) {
        ESP_LOGE("app", "esp_codec_dev_open: 16-bit samples only");
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    return pf_appapi_audio_open(h == H_SPK, rd32(p, 4), p[1]) == ESP_OK ? ESP_CODEC_DEV_OK : ESP_CODEC_DEV_DRV_ERR;
}

static int32_t w_esp_codec_dev_set_out_vol(wasm_exec_env_t env, uint32_t h, int32_t vol)
{
    if (h != H_SPK) {
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    return pf_appapi_audio_volume(vol) == ESP_OK ? ESP_CODEC_DEV_OK : ESP_CODEC_DEV_WRONG_STATE;
}

static int32_t w_esp_codec_dev_set_in_gain(wasm_exec_env_t env, uint32_t h, float db)
{
    if (h != H_MIC) {
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    return pf_appapi_audio_gain((int)db) == ESP_OK ? ESP_CODEC_DEV_OK : ESP_CODEC_DEV_WRONG_STATE;
}

/* blocks until all of it went through, in slices so a stop request gets through */
static int32_t codec_io(wasm_exec_env_t env, bool tx, uint32_t h, uint32_t data, int32_t len)
{
    if ((tx ? h != H_SPK : h != H_MIC) || len < 0) {
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    uint8_t *p = pf_wasm_app_ptr(env, data, (uint32_t)len);
    if (!p) {
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    size_t off = 0;
    while (off < (size_t)len && !pf_wasm_stopping()) {
        size_t n = 0;
        esp_err_t err = tx ? pf_appapi_audio_write(p + off, len - off, &n, 100)
                           : pf_appapi_audio_read(p + off, len - off, &n, 100);
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {
            return ESP_CODEC_DEV_WRONG_STATE;        /* not opened */
        }
        off += n;
    }
    return ESP_CODEC_DEV_OK;
}

static int32_t w_esp_codec_dev_write(wasm_exec_env_t env, uint32_t h, uint32_t data, int32_t len)
{
    CRUMB("esp_codec_dev_write");
    return codec_io(env, true, h, data, len);
}

static int32_t w_esp_codec_dev_read(wasm_exec_env_t env, uint32_t h, uint32_t data, int32_t len)
{
    CRUMB("esp_codec_dev_read");
    return codec_io(env, false, h, data, len);
}

static int32_t w_esp_codec_dev_close(wasm_exec_env_t env, uint32_t h)
{
    if (!codec_ok(h)) {
        return ESP_CODEC_DEV_INVALID_ARG;
    }
    pf_appapi_audio_close(h == H_SPK);
    return ESP_CODEC_DEV_OK;
}

static void w_esp_codec_dev_delete(wasm_exec_env_t env, uint32_t h)
{
    if (codec_ok(h)) {
        pf_appapi_audio_close(h == H_SPK);
    }
}

/* ================= motion sensor ================= */

static int32_t w_bsp_imu_init(wasm_exec_env_t env)
{
    CRUMB("bsp_imu_init");
    return pf_appapi_imu_init();
}

static NativeSymbol s_dev_symbols[] = {
    {"bsp_display_new",            w_bsp_display_new,            "(iii)i",     NULL},
    {"esp_lcd_panel_draw_bitmap",  w_esp_lcd_panel_draw_bitmap,  "(iiiiii)i",  NULL},
    {"esp_lcd_panel_disp_on_off",  w_esp_lcd_panel_disp_on_off,  "(ii)i",      NULL},
    {"bsp_display_brightness_set", w_bsp_display_brightness_set, "(i)i",       NULL},
    {"bsp_display_backlight_on",   w_bsp_display_backlight_on,   "()i",        NULL},
    {"bsp_display_backlight_off",  w_bsp_display_backlight_off,  "()i",        NULL},
    {"bsp_display_fill_rect",      w_bsp_display_fill_rect,      "(iiiii)i",   NULL},
    {"bsp_display_text",           w_bsp_display_text,           "(ii$iii)i",  NULL},
    {"ledc_timer_config",          w_ledc_timer_config,          "(i)i",       NULL},
    {"ledc_channel_config",        w_ledc_channel_config,        "(i)i",       NULL},
    {"ledc_set_duty",              w_ledc_set_duty,              "(iii)i",     NULL},
    {"ledc_update_duty",           w_ledc_update_duty,           "(ii)i",      NULL},
    {"ledc_get_duty",              w_ledc_get_duty,              "(ii)i",      NULL},
    {"ledc_set_freq",              w_ledc_set_freq,              "(iii)i",     NULL},
    {"ledc_stop",                  w_ledc_stop,                  "(iii)i",     NULL},
    {"adc_oneshot_new_unit",       w_adc_oneshot_new_unit,       "(ii)i",      NULL},
    {"adc_oneshot_config_channel", w_adc_oneshot_config_channel, "(iii)i",     NULL},
    {"adc_oneshot_read",           w_adc_oneshot_read,           "(iii)i",     NULL},
    {"adc_oneshot_del_unit",       w_adc_oneshot_del_unit,       "(i)i",       NULL},
    {"adc_oneshot_io_to_channel",  w_adc_oneshot_io_to_channel,  "(iii)i",     NULL},
    {"adc_cali_create_scheme_curve_fitting", w_adc_cali_create_scheme_curve_fitting, "(ii)i", NULL},
    {"adc_cali_raw_to_voltage",    w_adc_cali_raw_to_voltage,    "(iii)i",     NULL},
    {"adc_cali_delete_scheme_curve_fitting", w_adc_cali_delete_scheme_curve_fitting, "(i)i", NULL},
    {"bsp_i2c_init",               w_bsp_i2c_init,               "()i",        NULL},
    {"bsp_i2c_get_handle",         w_bsp_i2c_get_handle,         "()i",        NULL},
    {"i2c_new_master_bus",         w_i2c_new_master_bus,         "(ii)i",      NULL},
    {"i2c_del_master_bus",         w_i2c_del_master_bus,         "(i)i",       NULL},
    {"i2c_master_bus_add_device",  w_i2c_master_bus_add_device,  "(iii)i",     NULL},
    {"i2c_master_bus_rm_device",   w_i2c_master_bus_rm_device,   "(i)i",       NULL},
    {"i2c_master_transmit",        w_i2c_master_transmit,        "(iiii)i",    NULL},
    {"i2c_master_receive",         w_i2c_master_receive,         "(iiii)i",    NULL},
    {"i2c_master_transmit_receive", w_i2c_master_transmit_receive, "(iiiiii)i", NULL},
    {"i2c_master_probe",           w_i2c_master_probe,           "(iii)i",     NULL},
    {"bsp_keyboard_init",          w_bsp_keyboard_init,          "()i",        NULL},
    {"bsp_keyboard_read",          w_bsp_keyboard_read,          "(ii)i",      NULL},
    {"bsp_audio_codec_speaker_init", w_bsp_audio_codec_speaker_init, "()i",    NULL},
    {"bsp_audio_volume",             w_bsp_audio_volume,             "()i",    NULL},
    {"bsp_audio_codec_microphone_init", w_bsp_audio_codec_microphone_init, "()i", NULL},
    {"esp_codec_dev_open",         w_esp_codec_dev_open,         "(ii)i",      NULL},
    {"esp_codec_dev_set_out_vol",  w_esp_codec_dev_set_out_vol,  "(ii)i",      NULL},
    {"esp_codec_dev_set_in_gain",  w_esp_codec_dev_set_in_gain,  "(if)i",      NULL},
    {"esp_codec_dev_write",        w_esp_codec_dev_write,        "(iii)i",     NULL},
    {"esp_codec_dev_read",         w_esp_codec_dev_read,         "(iii)i",     NULL},
    {"esp_codec_dev_close",        w_esp_codec_dev_close,        "(i)i",       NULL},
    {"esp_codec_dev_delete",       w_esp_codec_dev_delete,       "(i)",        NULL},
    {"bsp_imu_init",               w_bsp_imu_init,               "()i",        NULL},
};

void pf_wasm_dev_register(void)
{
    wasm_runtime_register_natives("env", s_dev_symbols, sizeof(s_dev_symbols) / sizeof(s_dev_symbols[0]));
}
