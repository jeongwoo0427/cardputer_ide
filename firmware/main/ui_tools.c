/*
 * Tools: hardware tests for the Cardputer ADV.
 *   Keyboard, Display, Speaker (ES8311 + NS4150B), Microphone (ES8311 ADC),
 *   Motion sensor (BMI270), IR remote (NEC on G44), Grove I2C scan (G1 SCL, G2 SDA),
 *   SD card speed.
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

static const char *TAG = "tools";

/* ---------- small I2C helpers on the internal bus ---------- */

static i2c_master_dev_handle_t dev_open(uint8_t addr)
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

static bool wr8(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = {reg, v};
    return i2c_master_transmit(d, b, 2, 100) == ESP_OK;
}

static bool rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n)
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

static i2c_master_dev_handle_t codec_open(void)
{
    return dev_open(BOARD_I2C_ADDR_ES8311);
}

static bool codec_write(i2c_master_dev_handle_t d, const uint8_t (*seq)[2], int n)
{
    bool ok = true;
    for (int i = 0; i < n; i++) {
        ok &= wr8(d, seq[i][0], seq[i][1]);
    }
    return ok;
}

static i2s_chan_handle_t i2s_open(bool tx, uint32_t rate)
{
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    cc.dma_desc_num = 4;
    cc.dma_frame_num = 256;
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

static void i2s_close(i2s_chan_handle_t ch)
{
    if (ch) {
        i2s_channel_disable(ch);
        i2s_del_channel(ch);
    }
}

static const uint8_t SPK_ON[][2] = {
    {0x00, 0x80}, {0x01, 0xB5}, {0x02, 0x18}, {0x0D, 0x01}, {0x12, 0x00}, {0x13, 0x10}, {0x32, 0xBF}, {0x37, 0x08},
};
static const uint8_t MIC_ON[][2] = {
    {0x00, 0x80}, {0x01, 0xBA}, {0x02, 0x18}, {0x0D, 0x01}, {0x0E, 0x02}, {0x14, 0x10}, {0x17, 0xBF}, {0x1C, 0x6A},
};
static const uint8_t CODEC_OFF[][2] = {{0x0D, 0xFC}, {0x0E, 0x6A}, {0x12, 0x02}, {0x00, 0x00}};

static void audio_fail(const char *ttl, const char *what)
{
    const char *l[] = {what, "", "The codec (ES8311) did not", "answer on the internal I2C bus"};
    message(ttl, l, 4, C_ERR);
}

static void tool_speaker(void)
{
    i2c_master_dev_handle_t cd = codec_open();
    if (!cd || !codec_write(cd, SPK_ON, sizeof(SPK_ON) / 2)) {
        if (cd) {
            i2c_master_bus_rm_device(cd);
        }
        audio_fail("Speaker", "Could not start the speaker");
        return;
    }
    const uint32_t rate = 48000;
    i2s_chan_handle_t ch = i2s_open(true, rate);
    if (!ch) {
        codec_write(cd, CODEC_OFF, 4);
        i2c_master_bus_rm_device(cd);
        audio_fail("Speaker", "Could not start I2S");
        return;
    }
    static const int freqs[] = {262, 440, 880, 1000, 2000, 4000};
    int fi = 1, vol = 60;                     /* volume in % of the DAC range */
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
            char l[PF_UI_COLS + 1];
            snprintf(l, sizeof(l), " Tone      < %d Hz >", freqs[fi]);
            pf_ui_line(ROW_FIRST + 1, C_FG, C_BG, l);
            snprintf(l, sizeof(l), " Volume    < %d%% >", vol);
            pf_ui_line(ROW_FIRST + 2, C_FG, C_BG, l);
            pf_ui_line(ROW_FIRST + 4, on ? C_OK : C_DIM, C_BG, on ? " Playing" : " Stopped");
            pf_ui_line(ROW_FIRST + 6, C_DIM, C_BG, " Headphones: 3.5 mm jack");
            wr8(cd, 0x32, (uint8_t)(vol * 0xBF / 100));
            redraw = false;
        }
        float step = 2.0f * (float)M_PI * freqs[fi] / rate;
        for (int i = 0; i < 256; i++) {
            int16_t s = on ? (int16_t)(sinf(phase) * 12000) : 0;
            buf[2 * i] = buf[2 * i + 1] = s;
            phase += step;
            if (phase > 2.0f * (float)M_PI) {
                phase -= 2.0f * (float)M_PI;
            }
        }
        size_t w;
        i2s_channel_write(ch, buf, 256 * 2 * sizeof(int16_t), &w, 100);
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
            vol = vol >= 100 ? 100 : vol + 10;
        } else if (k_down(&k)) {
            vol = vol <= 0 ? 0 : vol - 10;
        }
    }
    free(buf);
    i2s_close(ch);
    codec_write(cd, CODEC_OFF, 4);
    i2c_master_bus_rm_device(cd);
}

static void tool_mic(void)
{
    i2c_master_dev_handle_t cd = codec_open();
    if (!cd || !codec_write(cd, MIC_ON, sizeof(MIC_ON) / 2)) {
        if (cd) {
            i2c_master_bus_rm_device(cd);
        }
        audio_fail("Microphone", "Could not start the microphone");
        return;
    }
    i2s_chan_handle_t ch = i2s_open(false, 32000);
    if (!ch) {
        codec_write(cd, CODEC_OFF, 4);
        i2c_master_bus_rm_device(cd);
        audio_fail("Microphone", "Could not start I2S");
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
        i2s_channel_read(ch, buf, 512 * 2 * sizeof(int16_t), &got, 200);
        int n = (int)(got / sizeof(int16_t));
        double sum = 0;
        int pk = 0;
        for (int i = 0; i < n; i++) {
            int v = abs(buf[i]);
            pk = v > pk ? v : pk;
            sum += (double)buf[i] * buf[i];
        }
        double rms = n ? sqrt(sum / n) : 0;
        int db = rms > 1 ? (int)(20 * log10(rms / 32768.0)) : -90;    /* dBFS */
        int lvl = db < -60 ? 0 : (db + 60) * 100 / 60;
        int64_t now = esp_timer_get_time();
        if (lvl >= peak_hold || now - peak_at > 1500000) {
            peak_hold = lvl;
            peak_at = now;
        }
        const int x0 = 8, w = PF_UI_W - 16, y = 2 * PF_UI_ROW_H + 2;
        int f = w * lvl / 100, p = w * peak_hold / 100;
        pf_ui_fill(x0, y, f, 14, lvl > 85 ? C_ERR : lvl > 60 ? C_WARN : C_OK);
        pf_ui_fill(x0 + f, y, w - f, 14, C_TILE);
        if (p > 1) {
            pf_ui_fill(x0 + p - 2, y, 2, 14, PF_WHITE);
        }
        char l[PF_UI_COLS + 1];
        snprintf(l, sizeof(l), " %d dBFS   peak %d%%", db, pk * 100 / 32768);
        pf_ui_line(ROW_FIRST + 3, C_FG, C_BG, l);
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && k_back(&k)) {
            break;
        }
    }
    free(buf);
    i2s_close(ch);
    codec_write(cd, CODEC_OFF, 4);
    i2c_master_bus_rm_device(cd);
}

/* ---------- motion sensor: BMI270 ---------- */

static bool imu_init(i2c_master_dev_handle_t d)
{
    uint8_t id = 0;
    if (!rd(d, 0x00, &id, 1) || id != 0x24) {
        ESP_LOGW(TAG, "BMI270 id 0x%02x", id);
        return false;
    }
    wr8(d, 0x7E, 0xB6);                           /* soft reset */
    vTaskDelay(pdMS_TO_TICKS(5));
    wr8(d, 0x7C, 0x00);                           /* power save off */
    vTaskDelay(pdMS_TO_TICKS(2));
    wr8(d, 0x59, 0x00);                           /* INIT_CTRL: start loading */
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
    wr8(d, 0x59, 0x01);                           /* INIT_CTRL: done */
    uint8_t st = 0;
    for (int t = 0; t < 30 && !(st & 1); t++) {
        vTaskDelay(pdMS_TO_TICKS(5));
        rd(d, 0x21, &st, 1);                      /* INTERNAL_STATUS: 1 = init ok */
    }
    if (!ok || !(st & 1)) {
        ESP_LOGW(TAG, "BMI270 init status 0x%02x", st);
        return false;
    }
    wr8(d, 0x7D, 0x0E);                           /* accel + gyro + temp on */
    wr8(d, 0x40, 0xA8);                           /* accel 100 Hz, normal */
    wr8(d, 0x41, 0x02);                           /* +-8 g */
    wr8(d, 0x42, 0xA9);                           /* gyro 200 Hz */
    wr8(d, 0x43, 0x00);                           /* +-2000 dps */
    return true;
}

static void tool_imu(void)
{
    i2c_master_dev_handle_t d = dev_open(BOARD_I2C_ADDR_BMI270);
    title("Motion sensor");
    clear_body();
    status(C_WARN, "Starting the sensor...");
    if (!d || !imu_init(d)) {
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
        rd(d, 0x0C, (uint8_t *)a, 6);
        rd(d, 0x12, (uint8_t *)g, 6);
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
    wr8(d, 0x7D, 0x00);                            /* sensor off */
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
        int pick = list_menu("IR remote", items, 6, &sel, " Enter: select  Esc: back", NULL);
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

/* ---------- Grove I2C scan ---------- */

static const char *i2c_name(uint8_t a)
{
    switch (a) {
    case 0x18: return "ES8311 audio codec";
    case 0x34: return "TCA8418 keyboard";
    case 0x68: case 0x69: return "BMI270 / IMU";
    case 0x3C: case 0x3D: return "OLED display?";
    case 0x40: return "INA219 / sensor?";
    case 0x44: case 0x45: return "SHT3x temp/hum?";
    case 0x48: return "ADS1115 / temp?";
    case 0x51: return "RTC (PCF8563)?";
    case 0x57: return "EEPROM?";
    case 0x5A: return "MLX90614 / touch?";
    case 0x5C: return "BH1750 / AM2320?";
    case 0x62: return "SCD4x CO2?";
    case 0x70: return "TCA9548 hub?";
    case 0x76: case 0x77: return "BMP280 / BME280?";
    default: return "";
    }
}

static int s_scan_ne = -1;
static void fill_scan(char l[][PF_UI_COLS + 1], int *n)
{
    static uint8_t ext[64], in[16];
    static int ni = -1;
    int ne = s_scan_ne;
    if (ne < 0) {
        ne = 0;
        i2c_master_bus_config_t bc = {
            .i2c_port = I2C_NUM_1, .sda_io_num = BOARD_GROVE_G2, .scl_io_num = BOARD_GROVE_G1,
            .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
        };
        i2c_master_bus_handle_t bus = NULL;
        if (i2c_new_master_bus(&bc, &bus) == ESP_OK) {
            for (uint8_t a = 0x08; a < 0x78 && ne < 64; a++) {
                if (i2c_master_probe(bus, a, 20) == ESP_OK) {
                    ext[ne++] = a;
                }
            }
            i2c_del_master_bus(bus);
        }
        ni = pf_board_i2c_scan(in, sizeof(in));
        s_scan_ne = ne;
    }
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "Grove port (G1 SCL, G2 SDA):");
    if (ne == 0) {
        snprintf(l[i++], PF_UI_COLS + 1, "  nothing found");
    }
    for (int k = 0; k < ne && i < INFO_MAX - 6; k++) {
        snprintf(l[i++], PF_UI_COLS + 1, "  0x%02X %.21s", ext[k], i2c_name(ext[k]));
    }
    l[i++][0] = '\0';
    snprintf(l[i++], PF_UI_COLS + 1, "Internal bus (G8 SDA, G9 SCL):");
    for (int k = 0; k < ni && i < INFO_MAX; k++) {
        snprintf(l[i++], PF_UI_COLS + 1, "  0x%02X %.21s", in[k], i2c_name(in[k]));
    }
    *n = i;
}

static void tool_i2c(void)
{
    title("Grove I2C scan");
    clear_body();
    status(C_WARN, "Scanning...");
    s_scan_ne = -1;
    info_screen("Grove I2C scan", fill_scan);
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

/* ---------- menu ---------- */

void tools_screen(void)
{
    static const char *const names[] = {"Keyboard", "Display", "Speaker", "Microphone", "Motion sensor",
                                        "IR remote", "Grove I2C scan", "SD card speed"};
    char r[8][PF_UI_COLS + 1];
    const char *items[8];
    for (int i = 0; i < 8; i++) {
        ui_row(r[i], sizeof(r[i]), ROW_GO, names[i], NULL);
        items[i] = r[i];
    }
    int sel = 0;
    while (1) {
        int pick = list_menu("Tools", items, 8, &sel, " Enter: open  Esc: back", NULL);
        switch (pick) {
        case 0: tool_keyboard(); break;
        case 1: tool_display(); break;
        case 2: tool_speaker(); break;
        case 3: tool_mic(); break;
        case 4: tool_imu(); break;
        case 5: tool_ir(); break;
        case 6: tool_i2c(); break;
        case 7: tool_sd(); break;
        default: return;
        }
    }
}
