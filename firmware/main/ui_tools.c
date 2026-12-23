/*
 * Tools: a grid of categories (Wi-Fi, Bluetooth, Ports, Audio, Sensors, Device),
 * each a list of tools. This file: the grid, the shared helpers, and the Audio,
 * Sensors and Device tools. Wi-Fi: ui_tools_net.c, Bluetooth: ui_tools_ble.c,
 * Ports: ui_tools_ports.c.
 * Codec and IMU register sequences follow M5Unified (MIT, M5Stack).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "board_pins.h"
#include "pf_board.h"
#include "ui_priv.h"
#include "bmi270_config.h"
#include "icons.h"
#include "ui_tools.h"
#include <dirent.h>
#include <errno.h>

static const char *TAG = "tools";

/* ---------- small I2C helpers on the internal bus ---------- */

i2c_master_dev_handle_t tools_dev_open(uint8_t addr)
{
    i2c_master_bus_handle_t bus = pf_board_i2c_bus();
    if (!bus) {
        return NULL;
    }
    i2c_device_config_t c = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000};
    i2c_master_dev_handle_t d = NULL;
    if (i2c_master_bus_add_device(bus, &c, &d) != ESP_OK) {
        return NULL;
    }
    return d;
}

bool tools_wr8(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = {reg, v};
    return i2c_master_transmit(d, b, 2, 100) == ESP_OK;
}

bool tools_rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n)
{
    return i2c_master_transmit_receive(d, &reg, 1, out, n, 100) == ESP_OK;
}


/* ---------- keyboard ---------- */

static const char *key_name(const pf_key_t *k, char *buf, size_t n)
{
    switch (k->key) {
    case PF_KEY_BACKSPACE: return "Backspace";
    case PF_KEY_TAB: return "Tab";
    case PF_KEY_ENTER: return "Enter";
    case PF_KEY_ESC: return "Esc";
    case PF_KEY_DELETE: return "Delete";
    case PF_KEY_UP: return "Up";
    case PF_KEY_DOWN: return "Down";
    case PF_KEY_LEFT: return "Left";
    case PF_KEY_RIGHT: return "Right";
    case PF_KEY_G0: return "G0 button";
    case ' ': return "Space";
    default:
        if (k->key >= PF_KEY_F1 && k->key <= PF_KEY_F1 + 11) {
            snprintf(buf, n, "F%d", k->key - PF_KEY_F1 + 1);
        } else if (k->key >= 0x21 && k->key <= 0x7e) {
            snprintf(buf, n, "'%c'", k->key);
        } else {
            snprintf(buf, n, "0x%03x", k->key);
        }
        return buf;
    }
}

static void kb_grid(int hr, int hc)
{
    /* 4 x 14 grid, 15 px cells, rows 5..8 */
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 14; c++) {
            int x = 8 + c * 16, y = 62 + r * 13;
            pf_ui_fill(x, y, 14, 11, (r == hr && c == hc) ? C_ACCENT : C_TILE);
        }
    }
}

static void tool_keyboard(void)
{
    title("Keyboard");
    clear_body();
    hint(" G0 or Esc twice: back");
    pf_ui_line(ROW_FIRST, C_DIM, C_BG, " Press any key");
    kb_grid(-1, -1);
    pf_kbd_flush();
    int64_t last_esc = 0;
    int count = 0;
    while (1) {
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(500))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_G0) {
            return;
        }
        if (k.key == PF_KEY_ESC) {
            int64_t now = esp_timer_get_time();
            if (now - last_esc < 1000000) {
                return;
            }
            last_esc = now;
        }
        count++;
        char nb[12], l[PF_UI_COLS + 1];
        snprintf(l, sizeof(l), " Key: %s", key_name(&k, nb, sizeof(nb)));
        pf_ui_line(ROW_FIRST, PF_WHITE, C_BG, l);
        snprintf(l, sizeof(l), " Mods:%s%s%s%s%s%s", k.mods ? "" : " none", k.mods & PF_MOD_SHIFT ? " Aa" : "",
                 k.mods & PF_MOD_FN ? " fn" : "", k.mods & PF_MOD_CTRL ? " ctrl" : "",
                 k.mods & PF_MOD_ALT ? " alt" : "", k.mods & PF_MOD_OPT ? " opt" : "");
        pf_ui_line(ROW_FIRST + 1, C_FG, C_BG, l);
        snprintf(l, sizeof(l), " Row %d, column %d  (#%d)", k.row, k.col, count);
        pf_ui_line(ROW_FIRST + 2, C_DIM, C_BG, l);
        kb_grid(k.row, k.col);
    }
}

/* ---------- display ---------- */

static void grad_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    int mode = *(int *)ctx;
    for (int y = 0; y < lines; y++) {
        for (int x = 0; x < PF_UI_W; x++) {
            uint16_t c;
            int v = x * 255 / (PF_UI_W - 1);
            if (mode == 0) {                    /* grey ramp, colour ramps below */
                int band = (y0 + y) * 4 / PF_UI_H;
                c = band == 0 ? PF_RGB(v, v, v) : band == 1 ? PF_RGB(v, 0, 0) : band == 2 ? PF_RGB(0, v, 0) : PF_RGB(0, 0, v);
            } else {                            /* 1 px checker: shows dead or stuck pixels */
                c = ((x + y0 + y) & 1) ? PF_WHITE : PF_BLACK;
            }
            buf[y * PF_UI_W + x] = pf_ui_px(c);
        }
    }
}

static void tool_display(void)
{
    static const uint16_t fills[] = {PF_RGB(255, 0, 0), PF_RGB(0, 255, 0), PF_RGB(0, 0, 255), PF_WHITE, PF_BLACK};
    static const char *const names[] = {"Red", "Green", "Blue", "White", "Black", "Ramps", "Checker"};
    int i = 0;
    pf_kbd_flush();
    while (1) {
        if (i < 5) {
            pf_ui_fill(0, 0, PF_UI_W, PF_UI_H, fills[i]);
        } else {
            int m = i - 5;
            pf_ui_render(0, PF_UI_H, grad_cb, &m);
        }
        char l[24];
        snprintf(l, sizeof(l), " %d/7 %s ", i + 1, names[i]);
        pf_ui_text_aa(2, PF_UI_H - 13, &pf_font_s, C_DIM, PF_BLACK, l);
        pf_key_t k;
        while (!pf_kbd_get(&k, portMAX_DELAY)) {
        }
        if (k_back(&k)) {
            break;
        }
        i = (k_left(&k) || k_up(&k)) ? (i + 6) % 7 : (i + 1) % 7;
    }
    pf_ui_clear(C_BG);
}

/* ---------- audio: ES8311 + I2S ---------- */

static bool codec_write(i2c_master_dev_handle_t d, const uint8_t (*seq)[2], int n)
{
    bool ok = true;
    for (int i = 0; i < n; i++) {
        ok &= tools_wr8(d, seq[i][0], seq[i][1]);
    }
    return ok;
}

static i2s_chan_handle_t i2s_open(bool tx, uint32_t rate, int bufs, int frames)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    cc.dma_desc_num = bufs;
    cc.dma_frame_num = frames;
    cc.auto_clear = tx;                  /* run dry: silence, not the last buffers again */
    i2s_chan_handle_t ch = NULL;
    if (i2s_new_channel(&cc, tx ? &ch : NULL, tx ? NULL : &ch) != ESP_OK) {
        return NULL;
    }
    i2s_std_config_t sc = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = BOARD_I2S_SCLK,
            .ws = BOARD_I2S_LRCK,
            .dout = tx ? BOARD_I2S_DSDIN : I2S_GPIO_UNUSED,
            .din = tx ? I2S_GPIO_UNUSED : BOARD_I2S_ASDOUT,
        },
    };
    if (i2s_channel_init_std_mode(ch, &sc) != ESP_OK || i2s_channel_enable(ch) != ESP_OK) {
        i2s_del_channel(ch);
        return NULL;
    }
    return ch;
}

/* MCLK comes from BCLK (x8, 256 fs) so the same settings work at any rate */
static const uint8_t SPK_ON[][2] = {
    {0x00, 0x80}, {0x01, 0xB5}, {0x02, 0x18}, {0x0D, 0x01}, {0x12, 0x00}, {0x13, 0x10}, {0x32, 0xBF}, {0x37, 0x08},
};
static const uint8_t MIC_ON[][2] = {
    {0x00, 0x80}, {0x01, 0xBA}, {0x02, 0x18}, {0x0D, 0x01}, {0x0E, 0x02}, {0x14, 0x10}, {0x17, 0xBF}, {0x1C, 0x6A},
};
static const uint8_t CODEC_OFF[][2] = {{0x0D, 0xFC}, {0x0E, 0x6A}, {0x12, 0x02}, {0x00, 0x00}};

/* the speaker that is open (one at a time: I2S 1), so a volume change reaches it */
static i2c_master_dev_handle_t s_spk;
static bool s_spk_alarm;
static portMUX_TYPE s_spk_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile int s_spk_busy;

static void spk_apply(void)
{
    taskENTER_CRITICAL(&s_spk_mux);
    i2c_master_dev_handle_t d = s_spk;
    if (d) {
        s_spk_busy = 1;
    }
    taskEXIT_CRITICAL(&s_spk_mux);
    if (d) {
        tools_wr8(d, 0x32, pf_volume_reg(100, s_spk_alarm));
        s_spk_busy = 0;
    }
}

static void spk_forget(i2c_master_dev_handle_t d)
{
    while (1) {
        taskENTER_CRITICAL(&s_spk_mux);
        if (!s_spk_busy) {
            if (s_spk == d) {
                s_spk = NULL;
            }
            taskEXIT_CRITICAL(&s_spk_mux);
            return;
        }
        taskEXIT_CRITICAL(&s_spk_mux);
        vTaskDelay(1);
    }
}

void tools_audio_alarm(tools_audio_t *a)
{
    s_spk_alarm = true;
    if (a->tx) {
        spk_apply();
    }
}

bool tools_audio_open(tools_audio_t *a, bool tx, uint32_t rate, const char *ttl)
{
    return tools_audio_open_ex(a, tx, rate, ttl, 4, 256);
}

bool tools_audio_open_ex(tools_audio_t *a, bool tx, uint32_t rate, const char *ttl, int bufs, int frames)
{
    memset(a, 0, sizeof(*a));
    a->tx = tx;
    a->rate = rate;
    a->codec = tools_dev_open(BOARD_I2C_ADDR_ES8311);
    bool ok = a->codec && (tx ? codec_write(a->codec, SPK_ON, sizeof(SPK_ON) / 2)
                              : codec_write(a->codec, MIC_ON, sizeof(MIC_ON) / 2));
    if (ok) {
        a->ch = i2s_open(tx, rate, bufs, frames);
        ok = a->ch != NULL;
    }
    if (ok && tx) {
        static bool listening;
        if (!listening) {
            listening = true;
            pf_volume_listen(spk_apply);
        }
        s_spk_alarm = false;
        s_spk = a->codec;
        spk_apply();
    }
    if (!ok && !ttl) {
        tools_audio_close(a);              /* quiet: no message (e.g. from a background task) */
    } else if (!ok) {
        tools_audio_close(a);
        const char *l[] = {tx ? "Could not start the speaker" : "Could not start the microphone", "",
                           "The codec (ES8311) did not", "answer, or I2S is busy"};
        message(ttl, l, 4, C_ERR);
    }
    return ok;
}

void tools_audio_close(tools_audio_t *a)
{
    if (a->ch) {
        i2s_channel_disable(a->ch);
        i2s_del_channel(a->ch);
        a->ch = NULL;
    }
    if (a->codec) {
        spk_forget(a->codec);
        codec_write(a->codec, CODEC_OFF, 4);
        i2c_master_bus_rm_device(a->codec);
        a->codec = NULL;
    }
}



void tools_audio_tone(tools_audio_t *a, int hz, int ms, int amp)
{
    int16_t buf[2 * 128];
    int total = (int)(a->rate * ms / 1000);
    float ph = 0, step = 2.0f * (float)M_PI * hz / a->rate;
    for (int done = 0; done < total; done += 128) {
        for (int i = 0; i < 128; i++) {
            int16_t v = (int16_t)(sinf(ph) * amp);
            buf[2 * i] = buf[2 * i + 1] = v;
            ph += step;
        }
        size_t w;
        i2s_channel_write(a->ch, buf, sizeof(buf), &w, 100);
    }
}

static void tool_speaker(void)
{
    tools_audio_t au;
    const uint32_t rate = 48000;
    if (!tools_audio_open(&au, true, rate, "Speaker")) {
        return;
    }
    static const int freqs[] = {262, 440, 880, 1000, 2000, 4000};
    int fi = 1, vol = -1;                     /* the volume shown */
    bool on = true;
    int16_t *buf = malloc(256 * 2 * sizeof(int16_t));
    float phase = 0;
    title("Speaker");
    clear_body();
    hint(" Enter:on/off <>:tone ;.:vol Esc");
    pf_kbd_flush();
    bool redraw = true;
    while (buf) {
        if (redraw) {
            char l[PF_UI_COLS + 1], v[16];
            snprintf(v, sizeof(v), "%d Hz", freqs[fi]);
            ui_row(l, sizeof(l), ROW_PICK, "Tone", v);
            pf_ui_rowf(ROW_FIRST + 1, C_FG, C_BG, " %s", l);
            vol = pf_volume_get();
            if (vol) {
                snprintf(v, sizeof(v), "%d%%", vol);
            } else {
                snprintf(v, sizeof(v), "Muted");
            }
            ui_row(l, sizeof(l), ROW_PICK, "Volume", v);
            pf_ui_rowf(ROW_FIRST + 2, C_FG, C_BG, " %s", l);
            pf_ui_line(ROW_FIRST + 4, on ? C_OK : C_DIM, C_BG, on ? " Playing" : " Stopped");
            pf_ui_line(ROW_FIRST + 6, C_DIM, C_BG, " Headphones: 3.5 mm jack");
            pf_ui_line(ROW_FIRST + 7, C_DIM, C_BG, " The one volume (also Fn+[ ])");
            redraw = false;
        }
        if (vol != pf_volume_get()) {
            redraw = true;                    /* changed with Fn+[ ] */
        }
        float step = 2.0f * (float)M_PI * freqs[fi] / rate;
        for (int i = 0; i < 256; i++) {
            int16_t v = on ? (int16_t)(sinf(phase) * 12000) : 0;
            buf[2 * i] = buf[2 * i + 1] = v;
            phase += step;
            if (phase > 2.0f * (float)M_PI) {
                phase -= 2.0f * (float)M_PI;
            }
        }
        size_t w;
        i2s_channel_write(au.ch, buf, 256 * 2 * sizeof(int16_t), &w, 100);
        pf_key_t k;
        if (!pf_kbd_get(&k, 0)) {
            continue;
        }
        redraw = true;
        if (k_back(&k)) {
            break;
        } else if (k_enter(&k)) {
            on = !on;
        } else if (k_left(&k)) {
            fi = (fi + 5) % 6;
        } else if (k_right(&k)) {
            fi = (fi + 1) % 6;
        } else if (k_up(&k)) {
            pf_volume_step(1);
        } else if (k_down(&k)) {
            pf_volume_step(-1);
        }
    }
    free(buf);
    tools_audio_close(&au);
}

/* level bar 0..100 with a peak marker, at pixel row y */
static void level_bar(int y, int h, int lvl, int peak)
{
    const int x0 = 8, w = PF_UI_W - 16;
    int f = w * lvl / 100, p = w * peak / 100;
    pf_ui_fill(x0, y, f, h, lvl > 85 ? C_ERR : lvl > 60 ? C_WARN : C_OK);
    pf_ui_fill(x0 + f, y, w - f, h, C_TILE);
    if (p > 1) {
        pf_ui_fill(x0 + p - 2, y, 2, h, PF_WHITE);
    }
}

int tools_rms_db(const int16_t *b, int n, int *peak_pct)
{
    double sum = 0;
    int pk = 0;
    for (int i = 0; i < n; i++) {
        int v = abs(b[i]);
        pk = v > pk ? v : pk;
        sum += (double)b[i] * b[i];
    }
    double rms = n ? sqrt(sum / n) : 0;
    if (peak_pct) {
        *peak_pct = pk * 100 / 32768;
    }
    return rms > 1 ? (int)(20 * log10(rms / 32768.0)) : -90;
}

static void tool_mic(void)
{
    tools_audio_t au;
    if (!tools_audio_open(&au, false, 32000, "Microphone")) {
        return;
    }
    int16_t *buf = malloc(512 * 2 * sizeof(int16_t));
    title("Microphone");
    clear_body();
    hint(" Speak or clap   Esc: back");
    pf_ui_line(ROW_FIRST, C_DIM, C_BG, " Level");
    pf_kbd_flush();
    int peak_hold = 0;
    int64_t peak_at = 0;
    while (buf) {
        size_t got = 0;
        i2s_channel_read(au.ch, buf, 512 * 2 * sizeof(int16_t), &got, 200);
        int pk;
        int db = tools_rms_db(buf, (int)(got / sizeof(int16_t)), &pk);
        int lvl = db < -60 ? 0 : (db + 60) * 100 / 60;
        int64_t now = esp_timer_get_time();
        if (lvl >= peak_hold || now - peak_at > 1500000) {
            peak_hold = lvl;
            peak_at = now;
        }
        level_bar(2 * PF_UI_ROW_H + 2, 14, lvl, peak_hold);
        pf_ui_rowf(ROW_FIRST + 3, C_FG, C_BG, " %d dBFS   peak %d%%", db, pk);
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && k_back(&k)) {
            break;
        }
    }
    free(buf);
    tools_audio_close(&au);
}

/* ---------- spectrum: 256-point FFT of the microphone ---------- */

static void fft(float *re, float *im, int n)
{
    for (int i = 1, j = 0; i < n; i++) {            /* bit reversal */
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -2.0f * (float)M_PI / len;
        float wr = cosf(ang), wi = sinf(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = i + k + len / 2;
                float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}

#define FFT_N   256
#define BARS    28
static void tool_spectrum(void)
{
    tools_audio_t au;
    const uint32_t rate = 16000;
    if (!tools_audio_open(&au, false, rate, "Spectrum")) {
        return;
    }
    int16_t *raw = malloc(FFT_N * 2 * sizeof(int16_t));
    float *re = malloc(FFT_N * sizeof(float)), *im = malloc(FFT_N * sizeof(float));
    uint8_t hold[BARS] = {0};
    title("Spectrum");
    clear_body();
    hint(" 0 to 8 kHz, log scale   Esc");
    const int top = 16, bottom = ROW_HINT * PF_UI_ROW_H - 14, bw = 8;
    pf_ui_text_aa(4, bottom + 2, &pf_font_s, C_DIM, C_BG, "100");
    pf_ui_text_aa(104, bottom + 2, &pf_font_s, C_DIM, C_BG, "1k");
    pf_ui_text_aa(200, bottom + 2, &pf_font_s, C_DIM, C_BG, "8k");
    pf_kbd_flush();
    while (raw && re && im) {
        size_t got = 0;
        i2s_channel_read(au.ch, raw, FFT_N * 2 * sizeof(int16_t), &got, 200);
        for (int i = 0; i < FFT_N; i++) {
            float w = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / (FFT_N - 1));   /* Hann */
            re[i] = (raw[2 * i] + raw[2 * i + 1]) * 0.5f * w;
            im[i] = 0;
        }
        fft(re, im, FFT_N);
        for (int b = 0; b < BARS; b++) {
            /* bins log spaced from 100 Hz to 8 kHz */
            float f0 = 100.0f * powf(80.0f, (float)b / BARS), f1 = 100.0f * powf(80.0f, (float)(b + 1) / BARS);
            int k0 = (int)(f0 * FFT_N / rate), k1 = (int)(f1 * FFT_N / rate);
            if (k1 <= k0) {
                k1 = k0 + 1;
            }
            float m = 0;
            for (int k = k0; k < k1 && k < FFT_N / 2; k++) {
                float v = re[k] * re[k] + im[k] * im[k];
                m = v > m ? v : m;
            }
            float db = m > 1 ? 10.0f * log10f(m) : 0;              /* ~0..130 */
            int h = (int)((db - 50) * (bottom - top) / 70);
            h = h < 0 ? 0 : h > bottom - top ? bottom - top : h;
            hold[b] = h > hold[b] ? h : (hold[b] > 2 ? hold[b] - 2 : 0);
            int x = 8 + b * bw;
            pf_ui_fill(x, top, bw - 2, bottom - top - h, C_BG);
            pf_ui_fill(x, bottom - h, bw - 2, h, b < 9 ? C_OK : b < 19 ? C_INFO : C_ACCENT);
            if (hold[b] > h) {
                pf_ui_fill(x, bottom - hold[b], bw - 2, 1, PF_WHITE);
            }
        }
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && k_back(&k)) {
            break;
        }
    }
    free(raw);
    free(re);
    free(im);
    tools_audio_close(&au);
}

/* ---------- recorder: WAV files on the SD card ---------- */

#define REC_DIR   "/sdcard/CardputerIDE/recordings"
#define REC_RATE  16000
#define REC_MAX_S 300

static void wav_header(uint8_t *h, uint32_t data_bytes)
{
    uint32_t rate = REC_RATE, byte_rate = REC_RATE * 2, riff = 36 + data_bytes;
    memcpy(h, "RIFF", 4);
    memcpy(h + 4, &riff, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    uint32_t fmt_len = 16;
    uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
    memcpy(h + 16, &fmt_len, 4);
    memcpy(h + 20, &pcm, 2);
    memcpy(h + 22, &ch, 2);
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &byte_rate, 4);
    memcpy(h + 32, &align, 2);
    memcpy(h + 34, &bits, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data_bytes, 4);
}

static void rec_record(void)
{
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(REC_DIR, 0775);
    char path[80];
    int num = 1;
    struct stat st;
    do {
        snprintf(path, sizeof(path), REC_DIR "/rec_%03d.wav", num++);
    } while (stat(path, &st) == 0 && num < 1000);
    FILE *f = fopen(path, "wb");
    if (!f) {
        const char *l[] = {"Could not create a file in", "CardputerIDE/recordings"};
        message("Recorder", l, 2, C_ERR);
        return;
    }
    uint8_t hdr[44];
    wav_header(hdr, 0);
    fwrite(hdr, 1, 44, f);
    tools_audio_t au;
    if (!tools_audio_open(&au, false, REC_RATE, "Recorder")) {
        fclose(f);
        unlink(path);
        return;
    }
    int16_t *buf = malloc(512 * 2 * sizeof(int16_t)), *mono = malloc(512 * sizeof(int16_t));
    title("Recorder");
    clear_body();
    hint(" Enter or Esc: stop");
    const char *b = strrchr(path, '/') + 1;
    pf_ui_rowf(ROW_FIRST, C_ERR, C_BG, " * Recording  %s", b);
    pf_kbd_flush();
    uint32_t bytes = 0;
    int64_t t0 = esp_timer_get_time();
    bool ok = buf && mono;
    while (ok) {
        size_t got = 0;
        i2s_channel_read(au.ch, buf, 512 * 2 * sizeof(int16_t), &got, 200);
        int n = (int)(got / 4);
        for (int i = 0; i < n; i++) {
            mono[i] = (int16_t)((buf[2 * i] + buf[2 * i + 1]) / 2);
        }
        ok = fwrite(mono, 2, n, f) == (size_t)n;
        bytes += n * 2;
        int s = (int)((esp_timer_get_time() - t0) / 1000000);
        int pk;
        int db = tools_rms_db(mono, n, &pk);
        level_bar(3 * PF_UI_ROW_H + 2, 10, db < -60 ? 0 : (db + 60) * 100 / 60, 0);
        pf_ui_rowf(ROW_FIRST + 4, C_FG, C_BG, " %d:%02d   %lu KB", s / 60, s % 60, (unsigned long)(bytes / 1024));
        if (s >= REC_MAX_S) {
            break;
        }
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && (k_back(&k) || k_enter(&k))) {
            break;
        }
    }
    tools_audio_close(&au);
    free(buf);
    free(mono);
    wav_header(hdr, bytes);
    fseek(f, 0, SEEK_SET);
    fwrite(hdr, 1, 44, f);
    fclose(f);
    if (!ok) {
        const char *l[] = {"The SD card stopped taking", "data: the recording is cut"};
        message("Recorder", l, 2, C_WARN);
    }
}

static void rec_play(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return;
    }
    uint8_t hdr[44];
    uint32_t rate = REC_RATE;
    if (fread(hdr, 1, 44, f) == 44 && memcmp(hdr, "RIFF", 4) == 0) {
        memcpy(&rate, hdr + 24, 4);
    }
    tools_audio_t au;
    if (rate < 8000 || rate > 48000 || !tools_audio_open(&au, true, rate, "Recorder")) {
        fclose(f);
        return;
    }
    int16_t *mono = malloc(256 * sizeof(int16_t)), *st = malloc(512 * sizeof(int16_t));
    title("Recorder");
    clear_body();
    hint(" Esc: stop");
    pf_ui_rowf(ROW_FIRST, C_OK, C_BG, " > Playing  %.18s", strrchr(path, '/') + 1);
    pf_kbd_flush();
    size_t n;
    uint32_t played = 0;
    while (mono && st && (n = fread(mono, 2, 256, f)) > 0) {
        for (size_t i = 0; i < n; i++) {
            st[2 * i] = st[2 * i + 1] = mono[i];
        }
        size_t w;
        i2s_channel_write(au.ch, st, n * 4, &w, 200);
        played += n;
        if (played % (rate / 2) < 256) {
            int s = played / rate;
            pf_ui_rowf(ROW_FIRST + 2, C_FG, C_BG, " %d:%02d", s / 60, s % 60);
        }
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && k_back(&k)) {
            break;
        }
    }
    free(mono);
    free(st);
    fclose(f);
    tools_audio_close(&au);
}

static void tool_recorder(void)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card"};
        message("Recorder", l, 1, C_WARN);
        return;
    }
    int sel = 0;
    while (1) {
        enum { MAXR = 24 };
        char (*names)[24] = calloc(MAXR, 24);
        char (*rows)[PF_UI_COLS + 1] = calloc(MAXR + 1, PF_UI_COLS + 1);
        if (!names || !rows) {
            free(names);
            free(rows);
            return;
        }
        const char *items[MAXR + 2];
        int n = 0;
        DIR *d = opendir(REC_DIR);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL && n < MAXR) {
                size_t l = strlen(e->d_name);
                if (l > 4 && l < 24 && strcasecmp(e->d_name + l - 4, ".wav") == 0) {
                    strlcpy(names[n++], e->d_name, 24);
                }
            }
            closedir(d);
        }
        qsort(names, n, 24, (int (*)(const void *, const void *))strcmp);
        ui_row(rows[0], PF_UI_COLS + 1, ROW_GO, "Record new", NULL);
        items[0] = rows[0];
        for (int i = 0; i < n; i++) {
            char p[80], v[12];
            struct stat st;
            snprintf(p, sizeof(p), REC_DIR "/%s", names[i]);
            int secs = stat(p, &st) == 0 ? (int)((st.st_size - 44) / (REC_RATE * 2)) : 0;
            snprintf(v, sizeof(v), "%d:%02d", secs / 60, secs % 60);
            ui_row(rows[i + 1], PF_UI_COLS + 1, ROW_GO, names[i], v);
            items[i + 1] = rows[i + 1];
        }
        int pick = list_menu("Recorder", items, n + 1, &sel, " Enter: record / play  Esc", NULL);
        char p[80] = "";
        if (pick > 0) {
            snprintf(p, sizeof(p), REC_DIR "/%s", names[pick - 1]);
        }
        free(names);
        free(rows);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            rec_record();
        } else {
            rec_play(p);
        }
    }
}

/* ---------- motion sensor: BMI270 ---------- */

bool tools_imu_init(i2c_master_dev_handle_t d)
{
    uint8_t id = 0;
    if (!tools_rd(d, 0x00, &id, 1) || id != 0x24) {
        ESP_LOGW(TAG, "BMI270 id 0x%02x", id);
        return false;
    }
    tools_wr8(d, 0x7E, 0xB6);                           /* soft reset */
    vTaskDelay(pdMS_TO_TICKS(5));
    tools_wr8(d, 0x7C, 0x00);                           /* power save off */
    vTaskDelay(pdMS_TO_TICKS(2));
    tools_wr8(d, 0x59, 0x00);                           /* INIT_CTRL: start loading */
    /* config blob in 128-byte bursts; INIT_ADDR is in 16-bit words */
    uint8_t *b = malloc(1 + 128);
    if (!b) {
        return false;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < sizeof(bmi270_config_file); i += 128) {
        size_t n = sizeof(bmi270_config_file) - i < 128 ? sizeof(bmi270_config_file) - i : 128;
        uint8_t a[3] = {0x5B, (uint8_t)((i >> 1) & 0x0F), (uint8_t)(i >> 5)};
        ok = i2c_master_transmit(d, a, 3, 100) == ESP_OK;
        b[0] = 0x5E;
        memcpy(b + 1, bmi270_config_file + i, n);
        ok = ok && i2c_master_transmit(d, b, n + 1, 200) == ESP_OK;
    }
    free(b);
    tools_wr8(d, 0x59, 0x01);                           /* INIT_CTRL: done */
    uint8_t st = 0;
    for (int t = 0; t < 30 && !(st & 1); t++) {
        vTaskDelay(pdMS_TO_TICKS(5));
        tools_rd(d, 0x21, &st, 1);                      /* INTERNAL_STATUS: 1 = init ok */
    }
    if (!ok || !(st & 1)) {
        ESP_LOGW(TAG, "BMI270 init status 0x%02x", st);
        return false;
    }
    tools_wr8(d, 0x7D, 0x0E);                           /* accel + gyro + temp on */
    tools_wr8(d, 0x40, 0xA8);                           /* accel 100 Hz, normal */
    tools_wr8(d, 0x41, 0x02);                           /* +-8 g */
    tools_wr8(d, 0x42, 0xA9);                           /* gyro 200 Hz */
    tools_wr8(d, 0x43, 0x00);                           /* +-2000 dps */
    return true;
}

static void tool_imu(void)
{
    i2c_master_dev_handle_t d = tools_dev_open(BOARD_I2C_ADDR_BMI270);
    title("Motion sensor");
    clear_body();
    status(C_WARN, "Starting the sensor...");
    if (!d || !tools_imu_init(d)) {
        if (d) {
            i2c_master_bus_rm_device(d);
        }
        const char *l[] = {"The motion sensor (BMI270)", "did not start", "", "It answers at I2C 0x69 on", "the internal bus"};
        message("Motion sensor", l, 5, C_ERR);
        return;
    }
    hint(" Tilt the Cardputer   Esc: back");
    status(C_DIM, "");
    pf_kbd_flush();
    float bx = 120, by = 72;
    int px = -1, py = -1;
    const int top = 3 * PF_UI_ROW_H + 2, bottom = ROW_STATUS * PF_UI_ROW_H - 4;
    pf_ui_fill(0, top - 2, PF_UI_W, 1, C_TILE);
    while (1) {
        int16_t a[3] = {0}, g[3] = {0};
        tools_rd(d, 0x0C, (uint8_t *)a, 6);
        tools_rd(d, 0x12, (uint8_t *)g, 6);
        float ax = a[0] * 8.0f / 32768, ay = a[1] * 8.0f / 32768, az = a[2] * 8.0f / 32768;
        char l[PF_UI_COLS + 1];
        snprintf(l, sizeof(l), " Accel g  %+.2f %+.2f %+.2f", ax, ay, az);
        pf_ui_line(ROW_FIRST, C_FG, C_BG, l);
        snprintf(l, sizeof(l), " Gyro dps %+5d %+5d %+5d", g[0] * 2000 / 32768, g[1] * 2000 / 32768,
                 g[2] * 2000 / 32768);
        pf_ui_line(ROW_FIRST + 1, C_DIM, C_BG, l);
        /* ball rolls with the tilt: +x (left value) moves it left, +y (middle value) down */
        bx -= ax * 12;
        by += ay * 12;
        bx = bx < 6 ? 6 : bx > PF_UI_W - 7 ? PF_UI_W - 7 : bx;
        by = by < top + 6 ? top + 6 : by > bottom - 6 ? bottom - 6 : by;
        if (px >= 0) {
            pf_ui_fill(px - 5, py - 5, 11, 11, C_BG);
        }
        px = (int)bx;
        py = (int)by;
        pf_ui_fill(px - 4, py - 5, 9, 11, C_ACCENT);
        pf_ui_fill(px - 5, py - 4, 11, 9, C_ACCENT);
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(30)) && k_back(&k)) {
            break;
        }
    }
    tools_wr8(d, 0x7D, 0x00);                            /* sensor off */
    i2c_master_bus_rm_device(d);
}

/* ---------- level: tilt angles ---------- */

static void tool_level(void)
{
    i2c_master_dev_handle_t d = tools_dev_open(BOARD_I2C_ADDR_BMI270);
    title("Level");
    clear_body();
    status(C_WARN, "Starting the sensor...");
    if (!d || !tools_imu_init(d)) {
        if (d) {
            i2c_master_bus_rm_device(d);
        }
        const char *l[] = {"The motion sensor (BMI270)", "did not start"};
        message("Level", l, 2, C_ERR);
        return;
    }
    status(C_DIM, "");
    hint(" Enter: set zero   Esc: back");
    pf_kbd_flush();
    float zr = 0, zp = 0, fr = 0, fp = 0;
    const int cx = 186, cy = 66, R = 34;
    int bx = -1, by = -1;
    /* bubble frame */
    for (int a = 0; a < 360; a += 3) {
        int x = cx + (int)(R * cosf(a * (float)M_PI / 180)), y = cy + (int)(R * sinf(a * (float)M_PI / 180));
        pf_ui_fill(x, y, 2, 2, C_TILE_EDGE);
    }
    pf_ui_fill(cx - R, cy, 2 * R, 1, C_TILE);
    pf_ui_fill(cx, cy - R, 1, 2 * R, C_TILE);
    while (1) {
        int16_t a[3] = {0};
        tools_rd(d, 0x0C, (uint8_t *)a, 6);
        float ax = a[0], ay = a[1], az = a[2];
        float roll = atan2f(ay, az) * 180 / (float)M_PI;
        float pitch = atan2f(-ax, sqrtf(ay * ay + az * az)) * 180 / (float)M_PI;
        fr = fr * 0.7f + roll * 0.3f;
        fp = fp * 0.7f + pitch * 0.3f;
        float r = fr - zr, p = fp - zp;
        bool flat = fabsf(r) < 1.0f && fabsf(p) < 1.0f;
        char l[24];
        snprintf(l, sizeof(l), "X %+6.1f", -p);
        pf_ui_text_aa(10, 30, &pf_font_l, flat ? C_OK : PF_WHITE, C_BG, l);
        snprintf(l, sizeof(l), "Y %+6.1f", r);
        pf_ui_text_aa(10, 58, &pf_font_l, flat ? C_OK : PF_WHITE, C_BG, l);
        pf_ui_text_aa(10, 86, &pf_font_s, C_DIM, C_BG, flat ? "level          " : "degrees        ");
        /* shown X grows -> bubble goes left; shown Y grows -> bubble goes down */
        int nx = cx - (int)(-p * R / 20), ny = cy + (int)(r * R / 20);
        float dx = nx - cx, dy = ny - cy, dd = sqrtf(dx * dx + dy * dy);
        if (dd > R - 6) {
            nx = cx + (int)(dx * (R - 6) / dd);
            ny = cy + (int)(dy * (R - 6) / dd);
        }
        if (nx != bx || ny != by) {
            if (bx >= 0) {
                pf_ui_fill(bx - 5, by - 5, 11, 11, C_BG);
                pf_ui_fill(cx - R + 1, cy, 2 * R - 2, 1, C_TILE);
                pf_ui_fill(cx, cy - R + 1, 1, 2 * R - 2, C_TILE);
            }
            bx = nx;
            by = ny;
            uint16_t c = flat ? C_OK : C_ACCENT;
            pf_ui_fill(bx - 4, by - 5, 9, 11, c);
            pf_ui_fill(bx - 5, by - 4, 11, 9, c);
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(40))) {
            if (k_back(&k)) {
                break;
            }
            if (k_enter(&k)) {
                zr = fr;
                zp = fp;
            }
        }
    }
    tools_wr8(d, 0x7D, 0x00);
    i2c_master_bus_rm_device(d);
}

/* ---------- IR remote: NEC ---------- */

static bool ir_send(uint8_t addr, uint8_t cmd)
{
    rmt_channel_handle_t tx = NULL;
    rmt_tx_channel_config_t tc = {
        .gpio_num = BOARD_IR_TX,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000,               /* 1 us ticks */
        .mem_block_symbols = 64,
        .trans_queue_depth = 1,
    };
    if (rmt_new_tx_channel(&tc, &tx) != ESP_OK) {
        return false;
    }
    rmt_carrier_config_t car = {.frequency_hz = 38000, .duty_cycle = 0.33f};
    rmt_apply_carrier(tx, &car);
    rmt_encoder_handle_t enc = NULL;
    rmt_copy_encoder_config_t ec = {};
    bool ok = rmt_new_copy_encoder(&ec, &enc) == ESP_OK && rmt_enable(tx) == ESP_OK;
    if (ok) {
        rmt_symbol_word_t s[34];
        int n = 0;
        s[n++] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 9000, .level1 = 0, .duration1 = 4500};
        uint32_t data = addr | ((uint32_t)(uint8_t)~addr << 8) | ((uint32_t)cmd << 16) | ((uint32_t)(uint8_t)~cmd << 24);
        for (int i = 0; i < 32; i++) {
            bool one = (data >> i) & 1;
            s[n++] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 560, .level1 = 0, .duration1 = one ? 1690 : 560};
        }
        s[n++] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 560, .level1 = 0, .duration1 = 0};
        rmt_transmit_config_t xc = {.loop_count = 0};
        ok = rmt_transmit(tx, enc, s, n * sizeof(rmt_symbol_word_t), &xc) == ESP_OK &&
             rmt_tx_wait_all_done(tx, 200) == ESP_OK;
        rmt_disable(tx);
    }
    if (enc) {
        rmt_del_encoder(enc);
    }
    rmt_del_channel(tx);
    return ok;
}

static uint8_t s_ir_addr = 0x00, s_ir_cmd = 0x45;

/* < > change the selected value by 1 (with Aa: by 16) */
static bool ir_key(const pf_key_t *k, int *sel, int *ret)
{
    if ((*sel == 0 || *sel == 1) && (k_left(k) || k_right(k))) {
        int d = (k->mods & PF_MOD_SHIFT) ? 16 : 1;
        uint8_t *v = *sel == 0 ? &s_ir_addr : &s_ir_cmd;
        *v = (uint8_t)(*v + (k_right(k) ? d : -d));
        *ret = -50;
        return true;
    }
    return false;
}

static void tool_ir(void)
{
    int sel = 0, sent = 0;
    while (1) {
        char r0[PF_UI_COLS + 1], r1[PF_UI_COLS + 1], r2[PF_UI_COLS + 1], v[8], info[PF_UI_COLS + 1];
        snprintf(v, sizeof(v), "0x%02X", s_ir_addr);
        ui_row(r0, sizeof(r0), ROW_PICK, "Address", v);
        snprintf(v, sizeof(v), "0x%02X", s_ir_cmd);
        ui_row(r1, sizeof(r1), ROW_PICK, "Command", v);
        ui_row(r2, sizeof(r2), ROW_GO, "Send", NULL);
        snprintf(info, sizeof(info), "\x02%s", sent > 0 ? "Sent (NEC, 38 kHz, G44)" : sent < 0 ? "Send failed" : "");
        const char *items[] = {r0, r1, r2, "\x02", info, "\x02" "< > change, Aa + < > by 16"};
        ui_list_key_hook(ir_key);
        int pick = list_menu("IR tester", items, 6, &sel, " Enter: select  Esc: back", NULL);
        if (pick == -50) {
            continue;
        }
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            s_ir_addr++;
        } else if (pick == 1) {
            s_ir_cmd++;
        } else if (pick == 2) {
            sent = ir_send(s_ir_addr, s_ir_cmd) ? 1 : -1;
        }
    }
}

/* ---------- SD card speed ---------- */

static void tool_sd(void)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card"};
        message("SD card speed", l, 1, C_WARN);
        return;
    }
    title("SD card speed");
    clear_body();
    hint(" Esc: back");
    const char *path = "/sdcard/.speedtest.tmp";
    const int chunk = 4096, total = 512 * 1024;
    uint8_t *buf = malloc(chunk);
    if (!buf) {
        return;
    }
    for (int i = 0; i < chunk; i++) {
        buf[i] = (uint8_t)i;
    }
    pf_ui_line(ROW_FIRST, C_DIM, C_BG, " Writing 512 KB...");
    int64_t t0 = esp_timer_get_time();
    FILE *f = fopen(path, "wb");
    bool ok = f != NULL;
    for (int w = 0; ok && w < total; w += chunk) {
        ok = fwrite(buf, 1, chunk, f) == (size_t)chunk;
    }
    if (f) {
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
    int64_t tw = esp_timer_get_time() - t0;
    char l[PF_UI_COLS + 1];
    if (ok) {
        snprintf(l, sizeof(l), " Write  %lld KB/s", (long long)total * 1000000 / 1024 / (tw ? tw : 1));
        pf_ui_line(ROW_FIRST, C_FG, C_BG, l);
        pf_ui_line(ROW_FIRST + 1, C_DIM, C_BG, " Reading 512 KB...");
        t0 = esp_timer_get_time();
        f = fopen(path, "rb");
        int got = 0, r;
        while (f && (r = (int)fread(buf, 1, chunk, f)) > 0) {
            got += r;
        }
        if (f) {
            fclose(f);
        }
        int64_t tr = esp_timer_get_time() - t0;
        snprintf(l, sizeof(l), " Read   %lld KB/s", (long long)got * 1000000 / 1024 / (tr ? tr : 1));
        pf_ui_line(ROW_FIRST + 1, C_FG, C_BG, l);
    } else {
        pf_ui_line(ROW_FIRST, C_ERR, C_BG, " Could not write a test file");
    }
    unlink(path);
    free(buf);
    pf_ui_line(ROW_FIRST + 3, C_DIM, C_BG, " (SPI bus, 4 KB blocks)");
    pf_kbd_flush();
    pf_key_t k;
    while (!pf_kbd_get(&k, portMAX_DELAY) || !k_back(&k)) {
    }
}

/* ---------- tile grid ---------- */

#define TG_COLS 3
#define TG_W    70
#define TG_H    48

static void tiles_draw(const tools_tile_t *t, int n, int sel)
{
    ui_btn_t b[6];
    int nb = n > 6 ? 6 : n;
    for (int i = 0; i < nb; i++) {
        b[i] = (ui_btn_t){.x = 8 + (i % TG_COLS) * 78, .y = 17 + (i / TG_COLS) * 53, .w = TG_W, .h = TG_H,
                          .sel = i == sel, .icon = t[i].icon, .isize = 24, .icon_dy = 17};
    }
    ui_buttons_render(15, 2 * 53 + 2, b, nb);
    for (int i = 0; i < nb; i++) {
        int len = (int)strlen(t[i].name);
        pf_ui_text_aa(b[i].x + TG_W / 2 - len * pf_font_s.w / 2, b[i].y + 32, &pf_font_s,
                      i == sel ? PF_WHITE : C_FG, ui_btn_face(i == sel), t[i].name);
    }
    pf_ui_text_center(ROW_HINT * PF_UI_ROW_H + 1, &pf_font_s, C_DIM, C_BG, t[sel].about);
}

int tools_tiles(const char *ttl, const tools_tile_t *t, int n, int *sel)
{
    title(ttl);
    clear_body();
    pf_ui_fill(0, PF_UI_ROWS * PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROWS * PF_UI_ROW_H, C_BG);
    if (*sel >= n) {
        *sel = 0;
    }
    tiles_draw(t, n, *sel);
    pf_kbd_flush();
    while (1) {
        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(500))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            tiles_draw(t, n, *sel);
            continue;
        }
        int s = *sel;
        if (k_back(&k)) {
            return -1;
        } else if (k_enter(&k)) {
            return *sel;
        } else if (k_left(&k) && s % TG_COLS > 0) {
            s--;
        } else if (k_right(&k) && s % TG_COLS < TG_COLS - 1 && s + 1 < n) {
            s++;
        } else if (k_up(&k) && s >= TG_COLS) {
            s -= TG_COLS;
        } else if (k_down(&k) && s + TG_COLS < n) {
            s += TG_COLS;
        } else if (k.key >= '1' && k.key < '1' + n) {
            *sel = k.key - '1';
            return *sel;
        }
        if (s != *sel) {
            *sel = s;
            tiles_draw(t, n, s);
        }
    }
}

/* ---------- categories ---------- */

typedef struct {
    const char *name;
    void (*run)(void);
} tool_t;

static void category(const char *ttl, const tool_t *t, int n)
{
    char r[10][PF_UI_COLS + 1];
    const char *items[10];
    for (int i = 0; i < n; i++) {
        ui_row(r[i], sizeof(r[i]), ROW_GO, t[i].name, NULL);
        items[i] = r[i];
    }
    int sel = 0;
    while (1) {
        int pick = list_menu(ttl, items, n, &sel, " Enter: open  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        t[pick].run();
    }
}

static const tool_t T_WIFI[] = {
    {"Scanner", tool_wifi_scan}, {"Channels", tool_wifi_channels}, {"Signal meter", tool_wifi_signal},
    {"Ping", tool_wifi_ping}, {"Speed test", tool_wifi_speed}, {"Devices on the LAN", tool_wifi_lan},
};
static const tool_t T_BT[] = {
    {"Scanner", tool_ble_scan}, {"Serial (BLE UART)", tool_ble_serial},
};
static const tool_t T_PORTS[] = {
    {"Serial terminal", tool_serial}, {"I2C scan", tool_i2c_scan}, {"I2C registers", tool_i2c_explorer},
    {"GPIO tester", tool_gpio}, {"Voltmeter", tool_volt}, {"Logic analyzer", tool_logic},
};
static const tool_t T_AUDIO[] = {
    {"Speaker", tool_speaker}, {"Microphone", tool_mic}, {"Spectrum", tool_spectrum}, {"Recorder", tool_recorder},
};
static const tool_t T_SENSORS[] = {
    {"Motion sensor", tool_imu}, {"Level", tool_level},
};
static const tool_t T_DEVICE[] = {
    {"Keyboard", tool_keyboard}, {"Display", tool_display}, {"IR tester", tool_ir}, {"SD card speed", tool_sd},
};
#define N(a) ((int)(sizeof(a) / sizeof(a[0])))

/* Network > Diagnostics */
void tools_wifi_screen(void)
{
    category("Network: Diagnostics", T_WIFI, N(T_WIFI));
}

void tools_screen(void)
{
    static const tools_tile_t tiles[] = {
        {icon_bt, "BLE", "Bluetooth scan, serial"},
        {icon_ports, "Ports", "Serial, I2C, GPIO, volts"},
        {icon_audio, "Audio", "Speaker, mic, spectrum, rec"},
        {icon_sensors, "Sensors", "Motion sensor, level"},
        {icon_device, "Device", "Keys, display, IR, SD speed"},
    };
    static int sel;
    while (1) {
        int pick = tools_tiles("Lab", tiles, N(tiles), &sel);
        switch (pick) {
        case 0: category("Lab: Bluetooth", T_BT, N(T_BT)); break;
        case 1: category("Lab: Ports", T_PORTS, N(T_PORTS)); break;
        case 2: category("Lab: Audio", T_AUDIO, N(T_AUDIO)); break;
        case 3: category("Lab: Sensors", T_SENSORS, N(T_SENSORS)); break;
        case 4: category("Lab: Device", T_DEVICE, N(T_DEVICE)); break;
        default: return;
        }
    }
}
