/*
 * Device API for apps: the checks and the bookkeeping behind the ESP-IDF-named imports
 * of C apps (pf_wasm) and the machine / lcd / cardputer modules of Python apps.
 *
 * An app only gets what is safe to hand out: the user pins, the backlight, the ADC1
 * channels, the internal and Grove I2C buses, the keyboard, the codec and the IMU.
 * The firmware's own resources stay out of reach (LEDC timer/channel 1 = backlight,
 * SPI buses of LCD and SD). pf_appapi_reset() gives everything back when the app ends.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "board_pins.h"
#include "pf_board.h"
#include "pf_kbd.h"
#include "pf_ui.h"
#include "pf_appapi.h"
#include "bmi270_config.h"

static const char *TAG = "appapi";

/* ================= bookkeeping ================= */

static volatile bool s_display;
static bool s_kbd;

#define LEDC_CHANNELS 8
#define LEDC_TIMERS   4
#define BL_TIMER      LEDC_TIMER_1      /* pf_idle.c */
#define BL_CHANNEL    LEDC_CHANNEL_1
static int s_ledc_pin[LEDC_CHANNELS] = {-1, -1, -1, -1, -1, -1, -1, -1};
static uint8_t s_ledc_bits[LEDC_TIMERS];
static int8_t s_ledc_timer_of[LEDC_CHANNELS];

#define MAX_DEV 8
static i2c_master_dev_handle_t s_dev[MAX_DEV];
static int s_dev_bus[MAX_DEV];
static uint16_t s_dev_addr[MAX_DEV];
static i2c_master_bus_handle_t s_grove;

static i2c_master_dev_handle_t s_codec;
static i2s_chan_handle_t s_tx, s_rx;
static int s_vol_scale = 100;          /* the app's speaker_volume: a share of the user's volume */
static portMUX_TYPE s_codec_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_codec_busy;      /* the volume listener is writing to s_codec */

static void audio_close_all(void);

void pf_appapi_reset(void)
{
    pf_app_synth_reset();               /* before audio_close_all: its task writes to the speaker */
    pf_app_http_reset();
    pf_app_parts_reset();
    audio_close_all();
    s_vol_scale = 100;
    for (int i = 0; i < MAX_DEV; i++) {
        if (s_dev[i]) {
            i2c_master_bus_rm_device(s_dev[i]);
            s_dev[i] = NULL;
        }
    }
    if (s_grove) {
        i2c_del_master_bus(s_grove);
        s_grove = NULL;
        gpio_reset_pin(BOARD_GROVE_G1);
        gpio_reset_pin(BOARD_GROVE_G2);
    }
    bool backlight_pwm = false;
    for (int c = 0; c < LEDC_CHANNELS; c++) {
        if (s_ledc_pin[c] >= 0) {
            ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)c, 0);
            if (s_ledc_pin[c] == BOARD_LCD_BL) {
                backlight_pwm = true;
            } else {
                gpio_reset_pin((gpio_num_t)s_ledc_pin[c]);
            }
            s_ledc_pin[c] = -1;
        }
    }
    memset(s_ledc_bits, 0, sizeof(s_ledc_bits));
    if (s_kbd) {
        pf_kbd_app_mode(PF_KBD_APP_OFF);
        s_kbd = false;
    }
    bool drew = s_display;
    s_display = false;
    pf_power_keep_on(false);
    pf_power_app_brightness(-1);
    if (drew || backlight_pwm) {
        pf_power_wake();            /* backlight back on its own LEDC channel, user's level */
    }
}

/* The REPL between statements: keys and the screen go back to its terminal (pins, PWM,
 * I2C and the rest stay set up for the next statement). true if the statement drew. */
bool pf_appapi_repl_pause(void)
{
    if (s_kbd) {
        pf_kbd_app_mode(PF_KBD_APP_OFF);
        s_kbd = false;
    }
    bool drew = s_display;
    if (drew) {
        s_display = false;
        pf_power_keep_on(false);
    }
    return drew;
}

/* ================= display ================= */

void pf_appapi_display_claim(void)
{
    if (!s_display) {
        s_display = true;
        pf_power_keep_on(true);
    }
}

bool pf_appapi_display_owned(void)
{
    return s_display;
}

esp_err_t pf_appapi_lcd_draw(int x0, int y0, int x1, int y1, const void *px)
{
    if (x0 < 0 || y0 < 0 || x1 > PF_APP_LCD_W || y1 > PF_APP_LCD_H || x1 <= x0 || y1 <= y0 || !px) {
        return ESP_ERR_INVALID_ARG;
    }
    pf_appapi_display_claim();
    pf_ui_draw_raw(x0, y0, x1, y1, px);
    return ESP_OK;
}

void pf_appapi_lcd_fill(int x, int y, int w, int h, uint16_t rgb565)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > PF_APP_LCD_W) w = PF_APP_LCD_W - x;
    if (y + h > PF_APP_LCD_H) h = PF_APP_LCD_H - y;
    if (w <= 0 || h <= 0) {
        return;
    }
    pf_appapi_display_claim();
    pf_ui_fill(x, y, w, h, rgb565);
}

void pf_appapi_lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font)
{
    if (!s || y < 0 || y >= PF_APP_LCD_H || x >= PF_APP_LCD_W) {
        return;
    }
    pf_appapi_display_claim();
    pf_ui_text_aa(x, y, font ? &pf_font_l : &pf_font_s, fg, bg, s);
}

void pf_appapi_brightness(int pct)
{
    pf_appapi_display_claim();
    pf_power_app_brightness(pct < 0 ? 0 : pct);
}

/* ================= LEDC ================= */

/* pins an app may drive with PWM: the free ones, the backlight, the IR LED */
static bool pwm_pin_ok(int gpio)
{
    switch (gpio) {
    case 1: case 2: case 3: case 4: case 5: case 6: case 13: case 15:
    case BOARD_LCD_BL: case BOARD_IR_TX:
        return true;
    default:
        return false;
    }
}

esp_err_t pf_appapi_ledc_timer(int timer, int bits, uint32_t hz)
{
    if (timer < 0 || timer >= LEDC_TIMERS || timer == BL_TIMER || bits < 1 || bits > 14 || !hz) {
        ESP_LOGE(TAG, "ledc_timer_config: timer %d / %d bits / %lu Hz not allowed (timer 1 is the backlight's)",
                 timer, bits, (unsigned long)hz);
        return ESP_ERR_INVALID_ARG;
    }
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = (ledc_timer_bit_t)bits,
        .timer_num = (ledc_timer_t)timer,
        .freq_hz = hz,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&t);
    if (err == ESP_OK) {
        s_ledc_bits[timer] = (uint8_t)bits;
    }
    return err;
}

static bool ch_ok(int ch)
{
    return ch >= 0 && ch < LEDC_CHANNELS && ch != BL_CHANNEL;
}

esp_err_t pf_appapi_ledc_channel(int ch, int gpio, int timer, uint32_t duty, int hpoint)
{
    if (!ch_ok(ch) || timer < 0 || timer >= LEDC_TIMERS || timer == BL_TIMER || !pwm_pin_ok(gpio)) {
        ESP_LOGE(TAG, "ledc_channel_config: channel %d / GPIO%d / timer %d not allowed", ch, gpio, timer);
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_ledc_bits[timer]) {
        ESP_LOGE(TAG, "ledc_channel_config: configure timer %d first (ledc_timer_config)", timer);
        return ESP_ERR_INVALID_STATE;
    }
    if (gpio == BOARD_LCD_BL) {
        pf_appapi_display_claim();      /* the app runs the backlight: keep the idle timer away */
    }
    ledc_channel_config_t c = {
        .gpio_num = gpio,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = (ledc_channel_t)ch,
        .timer_sel = (ledc_timer_t)timer,
        .duty = duty,
        .hpoint = hpoint,
    };
    esp_err_t err = ledc_channel_config(&c);
    if (err == ESP_OK) {
        s_ledc_pin[ch] = gpio;
        s_ledc_timer_of[ch] = (int8_t)timer;
    }
    return err;
}

esp_err_t pf_appapi_ledc_set_duty(int ch, uint32_t duty)
{
    if (!ch_ok(ch) || s_ledc_pin[ch] < 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, duty);
}

esp_err_t pf_appapi_ledc_update_duty(int ch)
{
    if (!ch_ok(ch) || s_ledc_pin[ch] < 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
}

uint32_t pf_appapi_ledc_get_duty(int ch)
{
    if (!ch_ok(ch) || s_ledc_pin[ch] < 0) {
        return 0;
    }
    return ledc_get_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch);
}

esp_err_t pf_appapi_ledc_set_freq(int timer, uint32_t hz)
{
    if (timer < 0 || timer >= LEDC_TIMERS || timer == BL_TIMER || !s_ledc_bits[timer] || !hz) {
        return ESP_ERR_INVALID_ARG;
    }
    return ledc_set_freq(LEDC_LOW_SPEED_MODE, (ledc_timer_t)timer, hz);
}

esp_err_t pf_appapi_ledc_stop(int ch, int idle_level)
{
    if (!ch_ok(ch) || s_ledc_pin[ch] < 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, idle_level ? 1 : 0);
}

/* ================= ADC ================= */

esp_err_t pf_appapi_adc_read(int ch, int atten, int *raw)
{
    return pf_board_adc_raw(ch, atten, raw);
}

esp_err_t pf_appapi_adc_to_mv(int ch, int atten, int raw, int *mv)
{
    return pf_board_adc_cal(ch, atten, raw, mv);
}

/* ================= I2C ================= */

static i2c_master_bus_handle_t bus_handle(int bus)
{
    return bus == PF_APP_BUS_INTERNAL ? pf_board_i2c_bus() : bus == PF_APP_BUS_GROVE ? s_grove : NULL;
}

int pf_appapi_i2c_bus(int sda, int scl, uint32_t hz)
{
    if (sda == BOARD_I2C_SDA && scl == BOARD_I2C_SCL) {
        return pf_board_i2c_bus() ? PF_APP_BUS_INTERNAL : 0;
    }
    if (sda == BOARD_GROVE_G2 && scl == BOARD_GROVE_G1) {
        if (!s_grove) {
            i2c_master_bus_config_t bc = {
                .i2c_port = I2C_NUM_1,
                .sda_io_num = BOARD_GROVE_G2,
                .scl_io_num = BOARD_GROVE_G1,
                .clk_source = I2C_CLK_SRC_DEFAULT,
                .glitch_ignore_cnt = 7,
                .flags.enable_internal_pullup = true,
            };
            if (i2c_new_master_bus(&bc, &s_grove) != ESP_OK) {
                s_grove = NULL;
                return 0;
            }
        }
        return PF_APP_BUS_GROVE;
    }
    ESP_LOGE(TAG, "I2C bus on SDA %d / SCL %d: use the internal bus (8/9) or Grove (2/1)", sda, scl);
    return 0;
}

esp_err_t pf_appapi_i2c_bus_del(int bus)
{
    if (bus == PF_APP_BUS_GROVE && s_grove) {
        for (int i = 0; i < MAX_DEV; i++) {
            if (s_dev[i] && s_dev_bus[i] == PF_APP_BUS_GROVE) {
                return ESP_ERR_INVALID_STATE;       /* like ESP-IDF: remove the devices first */
            }
        }
        i2c_del_master_bus(s_grove);
        s_grove = NULL;
        return ESP_OK;
    }
    return bus == PF_APP_BUS_INTERNAL ? ESP_OK : ESP_ERR_INVALID_ARG;   /* the internal bus stays */
}

int pf_appapi_i2c_add(int bus, uint16_t addr, uint32_t hz)
{
    i2c_master_bus_handle_t b = bus_handle(bus);
    if (!b || addr > 0x7F) {
        return 0;
    }
    for (int i = 0; i < MAX_DEV; i++) {
        if (!s_dev[i]) {
            i2c_device_config_t dc = {
                .dev_addr_length = I2C_ADDR_BIT_LEN_7,
                .device_address = addr,
                .scl_speed_hz = hz ? (hz > 1000000 ? 1000000 : hz) : 100000,
            };
            if (i2c_master_bus_add_device(b, &dc, &s_dev[i]) != ESP_OK) {
                s_dev[i] = NULL;
                return 0;
            }
            s_dev_bus[i] = bus;
            s_dev_addr[i] = addr;
            return i + 1;
        }
    }
    ESP_LOGE(TAG, "i2c_master_bus_add_device: at most %d devices", MAX_DEV);
    return 0;
}

esp_err_t pf_appapi_i2c_rm(int dev)
{
    if (dev < 1 || dev > MAX_DEV || !s_dev[dev - 1]) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = i2c_master_bus_rm_device(s_dev[dev - 1]);
    s_dev[dev - 1] = NULL;
    return err;
}

esp_err_t pf_appapi_i2c_xfer(int dev, const uint8_t *w, size_t wl, uint8_t *r, size_t rl, int timeout_ms)
{
    if (dev < 1 || dev > MAX_DEV || !s_dev[dev - 1]) {
        return ESP_ERR_INVALID_ARG;
    }
    i2c_master_dev_handle_t d = s_dev[dev - 1];
    int to = timeout_ms < 0 ? 1000 : timeout_ms;
    if (wl && rl) {
        esp_err_t err = i2c_master_transmit_receive(d, w, wl, r, rl, to);
        /* the app reads the keyboard chip itself: keep Esc working as the stop key */
        if (err == ESP_OK && s_dev_bus[dev - 1] == PF_APP_BUS_INTERNAL && s_dev_addr[dev - 1] == 0x34 && w[0] == 0x04) {
            for (size_t k = 0; k < rl; k++) {
                pf_kbd_raw_event(r[k]);
            }
        }
        return err;
    }
    if (wl) {
        return i2c_master_transmit(d, w, wl, to);
    }
    if (rl) {
        return i2c_master_receive(d, r, rl, to);
    }
    return ESP_OK;
}

esp_err_t pf_appapi_i2c_probe(int bus, uint16_t addr, int timeout_ms)
{
    i2c_master_bus_handle_t b = bus_handle(bus);
    if (!b) {
        return ESP_ERR_INVALID_ARG;
    }
    return i2c_master_probe(b, addr, timeout_ms < 0 ? 50 : timeout_ms);
}

/* ================= keyboard ================= */

void pf_appapi_kbd_raw(void)
{
    s_kbd = true;
    pf_kbd_app_mode(PF_KBD_APP_RAW);
}

bool pf_appapi_key(pf_key_t *k, int timeout_ms)
{
    if (!s_kbd) {
        s_kbd = true;
        pf_kbd_app_mode(PF_KBD_APP_KEYS);
    }
    return pf_kbd_app_get(k, timeout_ms > 0 ? pdMS_TO_TICKS(timeout_ms) : 0);
}

/* ================= audio: ES8311 + I2S ================= */

/* MCLK comes from BCLK (x8, 256 fs) so the same settings work at any rate (ui_tools.c) */
static const uint8_t SPK_ON[][2] = {
    {0x00, 0x80}, {0x01, 0xB5}, {0x02, 0x18}, {0x0D, 0x01}, {0x12, 0x00}, {0x13, 0x10}, {0x32, 0xBF}, {0x37, 0x08},
};
static const uint8_t MIC_ON[][2] = {
    {0x00, 0x80}, {0x01, 0xBA}, {0x02, 0x18}, {0x0D, 0x01}, {0x0E, 0x02}, {0x14, 0x10}, {0x17, 0xBF}, {0x1C, 0x6A},
};
static const uint8_t CODEC_OFF[][2] = {{0x0D, 0xFC}, {0x0E, 0x6A}, {0x12, 0x02}, {0x00, 0x00}};

static bool codec_wr(uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return s_codec && i2c_master_transmit(s_codec, b, 2, 100) == ESP_OK;
}

static bool codec_seq(const uint8_t (*seq)[2], int n)
{
    bool ok = true;
    for (int i = 0; i < n; i++) {
        ok &= codec_wr(seq[i][0], seq[i][1]);
    }
    return ok;
}

/* the user changed the volume (another task): the open speaker follows */
static void volume_changed(void)
{
    taskENTER_CRITICAL(&s_codec_mux);
    i2c_master_dev_handle_t d = s_tx ? s_codec : NULL;
    if (d) {
        s_codec_busy = 1;
    }
    taskEXIT_CRITICAL(&s_codec_mux);
    if (d) {
        uint8_t b[2] = {0x32, pf_volume_reg(s_vol_scale, false)};
        i2c_master_transmit(d, b, 2, 100);
        s_codec_busy = 0;
    }
}

static void audio_close_all(void)
{
    pf_appapi_audio_close(true);
    pf_appapi_audio_close(false);
}

esp_err_t pf_appapi_audio_open(bool tx, uint32_t rate, int channels)
{
    if (rate < 8000 || rate > 48000 || (channels != 1 && channels != 2)) {
        return ESP_ERR_INVALID_ARG;
    }
    audio_close_all();                       /* one direction at a time: they share the pins */
    if (!s_codec) {
        i2c_device_config_t dc = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = BOARD_I2C_ADDR_ES8311,
            .scl_speed_hz = 400000,
        };
        if (!pf_board_i2c_bus() || i2c_master_bus_add_device(pf_board_i2c_bus(), &dc, &s_codec) != ESP_OK) {
            s_codec = NULL;
            return ESP_ERR_NOT_FOUND;
        }
    }
    if (!(tx ? codec_seq(SPK_ON, sizeof(SPK_ON) / 2) : codec_seq(MIC_ON, sizeof(MIC_ON) / 2))) {
        return ESP_ERR_NOT_FOUND;
    }
    if (tx) {
        static bool listening;
        if (!listening) {
            listening = true;
            pf_volume_listen(volume_changed);
        }
        codec_wr(0x32, pf_volume_reg(s_vol_scale, false));
    }
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = 256;
    i2s_chan_handle_t ch = NULL;
    esp_err_t err = i2s_new_channel(&cc, tx ? &ch : NULL, tx ? NULL : &ch);
    if (err != ESP_OK) {
        return err;
    }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        channels == 1 ? I2S_SLOT_MODE_MONO : I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_SCLK,
            .ws = BOARD_I2S_LRCK,
            .dout = tx ? BOARD_I2S_DSDIN : I2S_GPIO_UNUSED,
            .din = tx ? I2S_GPIO_UNUSED : BOARD_I2S_ASDOUT,
        },
    };
    err = i2s_channel_init_std_mode(ch, &sc);
    if (err == ESP_OK) {
        err = i2s_channel_enable(ch);
    }
    if (err != ESP_OK) {
        i2s_del_channel(ch);
        return err;
    }
    if (tx) {
        s_tx = ch;
    } else {
        s_rx = ch;
    }
    return ESP_OK;
}

esp_err_t pf_appapi_audio_write(const void *buf, size_t len, size_t *done, int timeout_ms)
{
    *done = 0;
    return s_tx ? i2s_channel_write(s_tx, buf, len, done, timeout_ms) : ESP_ERR_INVALID_STATE;
}

esp_err_t pf_appapi_audio_read(void *buf, size_t len, size_t *done, int timeout_ms)
{
    *done = 0;
    return s_rx ? i2s_channel_read(s_rx, buf, len, done, timeout_ms) : ESP_ERR_INVALID_STATE;
}

/* an app's volume is a share of the user's one (Fn+[ / Fn+], Settings) */
esp_err_t pf_appapi_audio_volume(int pct)
{
    s_vol_scale = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    return codec_wr(0x32, pf_volume_reg(s_vol_scale, false)) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

int pf_appapi_audio_master(void)
{
    return pf_volume_get();
}

esp_err_t pf_appapi_audio_gain(int db)
{
    int step = db < 0 ? 0 : db > 30 ? 10 : db / 3;          /* PGA: 0-30 dB in 3 dB steps */
    return codec_wr(0x14, (uint8_t)(0x10 | step)) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void pf_appapi_audio_close(bool tx)
{
    i2s_chan_handle_t *ch = tx ? &s_tx : &s_rx;
    if (*ch) {
        i2s_channel_disable(*ch);
        i2s_del_channel(*ch);
        *ch = NULL;
    }
    if (!s_tx && !s_rx && s_codec) {
        codec_seq(CODEC_OFF, 4);
        i2c_master_dev_handle_t d = s_codec;
        while (1) {                    /* not while the volume listener writes to it */
            taskENTER_CRITICAL(&s_codec_mux);
            if (!s_codec_busy) {
                s_codec = NULL;
                taskEXIT_CRITICAL(&s_codec_mux);
                break;
            }
            taskEXIT_CRITICAL(&s_codec_mux);
            vTaskDelay(1);
        }
        i2c_master_bus_rm_device(d);
    }
}

/* ================= motion sensor: BMI270 ================= */

static bool imu_wr(i2c_master_dev_handle_t d, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = {reg, val};
    return i2c_master_transmit(d, b, 2, 100) == ESP_OK;
}

static bool imu_rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(d, &reg, 1, val, 1, 100) == ESP_OK;
}

esp_err_t pf_appapi_imu_init(void)
{
    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_I2C_ADDR_BMI270,
        .scl_speed_hz = 400000,
    };
    i2c_master_dev_handle_t d;
    if (!pf_board_i2c_bus() || i2c_master_bus_add_device(pf_board_i2c_bus(), &dc, &d) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t id = 0, st = 0;
    esp_err_t err = ESP_OK;
    if (!imu_rd(d, 0x00, &id) || id != 0x24) {
        err = ESP_ERR_NOT_FOUND;
        goto out;
    }
    uint8_t ctrl = 0;
    if (imu_rd(d, 0x21, &st) && (st & 1) && imu_rd(d, 0x7D, &ctrl) && (ctrl & 0x06) == 0x06) {
        goto out;                                   /* already running (the IMU tool or an earlier call) */
    }
    imu_wr(d, 0x7E, 0xB6);                          /* soft reset */
    vTaskDelay(pdMS_TO_TICKS(5));
    imu_wr(d, 0x7C, 0x00);                          /* power save off */
    vTaskDelay(pdMS_TO_TICKS(2));
    imu_wr(d, 0x59, 0x00);                          /* INIT_CTRL: start loading */
    uint8_t b[1 + 128];
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(bmi270_config_file); i += 128) {
        size_t n = sizeof(bmi270_config_file) - i < 128 ? sizeof(bmi270_config_file) - i : 128;
        uint8_t a[3] = {0x5B, (uint8_t)((i >> 1) & 0x0F), (uint8_t)(i >> 5)};
        ok = i2c_master_transmit(d, a, 3, 100) == ESP_OK;
        b[0] = 0x5E;
        memcpy(b + 1, bmi270_config_file + i, n);
        ok = ok && i2c_master_transmit(d, b, n + 1, 200) == ESP_OK;
    }
    imu_wr(d, 0x59, 0x01);                          /* INIT_CTRL: done */
    st = 0;
    for (int t = 0; t < 30 && !(st & 1); t++) {
        vTaskDelay(pdMS_TO_TICKS(5));
        imu_rd(d, 0x21, &st);                       /* INTERNAL_STATUS: 1 = init ok */
    }
    if (!ok || !(st & 1)) {
        ESP_LOGW(TAG, "BMI270 init status 0x%02x", st);
        err = ESP_FAIL;
        goto out;
    }
    imu_wr(d, 0x7D, 0x0E);                          /* accel + gyro + temp on */
    imu_wr(d, 0x40, 0xA8);                          /* accel 100 Hz, normal */
    imu_wr(d, 0x41, 0x02);                          /* +-8 g */
    imu_wr(d, 0x42, 0xA9);                          /* gyro 200 Hz */
    imu_wr(d, 0x43, 0x00);                          /* +-2000 dps */
out:
    i2c_master_bus_rm_device(d);
    return err;
}
