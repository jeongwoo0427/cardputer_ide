/*
 * Logger (Apps > Logger): sensor readings into a CSV file on the SD card, with a live graph.
 *
 *   Setup     which sensors, how often; Start; the saved logs (in Files)
 *   Logging   time, rows, the latest values and a graph of one column (Up / Down picks it);
 *             Enter or Esc stops. The screen may dim and turn off; the Cardputer does not
 *             deep-sleep while it logs.
 *
 * Files: CardputerIDE/logs/<date>-<time>.csv (log-<n>.csv while the clock is not set):
 *   t_s,time,battery_V,...      t_s: seconds since the start; time: the clock, if set.
 * A reading that failed is an empty cell. The WebIDE opens these files as charts.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs.h"
#include "board_pins.h"
#include "pf_board.h"
#include "app_cfg.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define LOG_DIR   "/sdcard/CardputerIDE/logs"
#define MAX_COLS  16
#define HIST      200               /* graph points kept per column */
#define TIME_SET  1735689600

/* ---------- settings ---------- */

enum { G_BAT, G_CHIP, G_IMU, G_MIC, G_WIFI, G_N };
enum { GROVE_OFF, GROVE_ENV, GROVE_VOLTS, GROVE_N };
static const char *const GROVE_NAME[GROVE_N] = {"off", "ENV unit", "voltages"};
static const int EVERY_MS[] = {100, 250, 500, 1000, 2000, 5000, 10000, 30000, 60000, 300000, 600000};
static const char *const EVERY_NAME[] = {"0.1 s", "0.25 s", "0.5 s", "1 s", "2 s", "5 s", "10 s", "30 s", "1 min", "5 min", "10 min"};
#define N_EVERY ((int)(sizeof(EVERY_MS) / sizeof(EVERY_MS[0])))

typedef struct {
    uint8_t on[G_N];
    uint8_t grove;
    uint8_t every;
} log_cfg_t;

static log_cfg_t s_cfg = {.on = {1, 1, 0, 0, 0}, .grove = GROVE_OFF, .every = 3};

/* CardputerIDE/config/logger.txt: battery chip motion sound wifi = on/off, grove, every_ms */
static const char *const CFG_ON[G_N] = {"battery", "chip", "motion", "sound", "wifi"};
static const char *const CFG_GROVE[GROVE_N] = {"off", "env", "volts"};

static void cfg_load(void)
{
    char v[16];
    for (int i = 0; i < G_N; i++) {
        if (appcfg_get("logger", CFG_ON[i], v, sizeof(v))) {
            s_cfg.on[i] = !strcmp(v, "on");
        }
    }
    if (appcfg_get("logger", "grove", v, sizeof(v))) {
        for (int i = 0; i < GROVE_N; i++) {
            if (!strcmp(v, CFG_GROVE[i])) {
                s_cfg.grove = i;
            }
        }
    }
    int ms = appcfg_get_int("logger", "every_ms", EVERY_MS[s_cfg.every]);
    for (int i = 0; i < N_EVERY; i++) {
        if (EVERY_MS[i] == ms) {
            s_cfg.every = i;
        }
    }
}

static void cfg_save(void)
{
    for (int i = 0; i < G_N; i++) {
        appcfg_set("logger", CFG_ON[i], s_cfg.on[i] ? "on" : "off");
    }
    appcfg_set("logger", "grove", CFG_GROVE[s_cfg.grove]);
    appcfg_set_int("logger", "every_ms", EVERY_MS[s_cfg.every]);
}

/* ---------- sensors ---------- */

typedef struct {
    const char *name;               /* CSV header: name_unit */
    const char *label;              /* on the screen */
    float v;
    bool ok;
    float hist[HIST];
    int nh;
} col_t;

typedef struct {
    col_t col[MAX_COLS];
    int n;
    int c_bat, c_chip, c_imu, c_mic, c_env_t, c_env_h, c_env_p, c_g1, c_wifi;   /* first column of each, -1 none */
    i2c_master_dev_handle_t imu;
    tools_audio_t mic;
    int16_t *mic_buf;
    i2c_master_bus_handle_t grove;
    i2c_master_dev_handle_t sht, bmp;
    int sht_model;                  /* 3 or 4 */
    uint16_t t1, p1;                /* BMP280 calibration */
    int16_t t2, t3, p2, p3, p4, p5, p6, p7, p8, p9;
} sens_t;

static int add_col(sens_t *s, const char *name, const char *label)
{
    if (s->n >= MAX_COLS) {
        return -1;
    }
    s->col[s->n].name = name;
    s->col[s->n].label = label;
    return s->n++;
}

static bool rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, int n)
{
    return i2c_master_transmit_receive(d, &reg, 1, out, n, 100) == ESP_OK;
}

static i2c_master_dev_handle_t grove_dev(sens_t *s, uint8_t addr)
{
    if (i2c_master_probe(s->grove, addr, 50) != ESP_OK) {
        return NULL;
    }
    i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 100000};
    i2c_master_dev_handle_t d = NULL;
    return i2c_master_bus_add_device(s->grove, &dc, &d) == ESP_OK ? d : NULL;
}

static bool bmp_init(sens_t *s)
{
    uint8_t id = 0, c[24];
    if (!rd(s->bmp, 0xD0, &id, 1) || id != 0x58 || !rd(s->bmp, 0x88, c, 24)) {
        return false;
    }
#define U16(i) (uint16_t)(c[i] | (c[(i) + 1] << 8))
    s->t1 = U16(0), s->t2 = (int16_t)U16(2), s->t3 = (int16_t)U16(4);
    s->p1 = U16(6), s->p2 = (int16_t)U16(8), s->p3 = (int16_t)U16(10), s->p4 = (int16_t)U16(12);
    s->p5 = (int16_t)U16(14), s->p6 = (int16_t)U16(16), s->p7 = (int16_t)U16(18), s->p8 = (int16_t)U16(20);
    s->p9 = (int16_t)U16(22);
#undef U16
    uint8_t cfg[2] = {0xF5, 0x10}, meas[2] = {0xF4, 0x57};     /* filter x16; osrs x2 / x16, normal */
    return i2c_master_transmit(s->bmp, cfg, 2, 100) == ESP_OK && i2c_master_transmit(s->bmp, meas, 2, 100) == ESP_OK;
}

static bool bmp_read(sens_t *s, float *t_c, float *p_hpa)
{
    uint8_t r[6];
    if (!rd(s->bmp, 0xF7, r, 6)) {
        return false;
    }
    int32_t ap = (r[0] << 12) | (r[1] << 4) | (r[2] >> 4), at = (r[3] << 12) | (r[4] << 4) | (r[5] >> 4);
    double v1 = (at / 16384.0 - s->t1 / 1024.0) * s->t2;
    double v2 = (at / 131072.0 - s->t1 / 8192.0) * (at / 131072.0 - s->t1 / 8192.0) * s->t3;
    double tf = v1 + v2;
    *t_c = (float)(tf / 5120.0);
    v1 = tf / 2.0 - 64000.0;
    v2 = v1 * v1 * s->p6 / 32768.0 + v1 * s->p5 * 2.0;
    v2 = v2 / 4.0 + s->p4 * 65536.0;
    v1 = (s->p3 * v1 * v1 / 524288.0 + s->p2 * v1) / 524288.0;
    v1 = (1.0 + v1 / 32768.0) * s->p1;
    if (v1 == 0) {
        return false;
    }
    double p = 1048576.0 - ap;
    p = (p - v2 / 4096.0) * 6250.0 / v1;
    p = p + (s->p9 * p * p / 2147483648.0 + p * s->p8 / 32768.0 + s->p7) / 16.0;
    *p_hpa = (float)(p / 100.0);
    return true;
}

static uint8_t sht_crc(const uint8_t *p)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < 2; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = crc & 0x80 ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static bool sht_read(sens_t *s, int model, float *t, float *h)
{
    uint8_t c3[2] = {0x24, 0x00}, c4[1] = {0xFD}, r[6];
    if ((model == 4 ? i2c_master_transmit(s->sht, c4, 1, 100) : i2c_master_transmit(s->sht, c3, 2, 100)) != ESP_OK) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    if (i2c_master_receive(s->sht, r, 6, 100) != ESP_OK || sht_crc(r) != r[2] || sht_crc(r + 3) != r[5]) {
        return false;
    }
    *t = -45.0f + 175.0f * ((r[0] << 8) | r[1]) / 65535.0f;
    float rh = model == 4 ? -6.0f + 125.0f * ((r[3] << 8) | r[4]) / 65535.0f : 100.0f * ((r[3] << 8) | r[4]) / 65535.0f;
    *h = rh < 0 ? 0 : rh > 100 ? 100 : rh;
    return true;
}

/* Open what the settings ask for; false (with a message) if nothing can be logged. */
static bool sens_open(sens_t *s)
{
    memset(s, 0, sizeof(*s));
    s->c_bat = s->c_chip = s->c_imu = s->c_mic = s->c_env_t = s->c_env_h = s->c_env_p = s->c_g1 = s->c_wifi = -1;
    if (s_cfg.on[G_BAT]) {
        s->c_bat = add_col(s, "battery_V", "battery V");
        add_col(s, "battery_pct", "battery %");
    }
    if (s_cfg.on[G_CHIP]) {
        s->c_chip = add_col(s, "chip_C", "chip C");
    }
    if (s_cfg.on[G_IMU]) {
        s->imu = tools_dev_open(BOARD_I2C_ADDR_BMI270);
        if (s->imu && tools_imu_init(s->imu)) {
            s->c_imu = add_col(s, "accel_x_g", "accel x g");
            add_col(s, "accel_y_g", "accel y g");
            add_col(s, "accel_z_g", "accel z g");
            add_col(s, "gyro_x_dps", "gyro x dps");
            add_col(s, "gyro_y_dps", "gyro y dps");
            add_col(s, "gyro_z_dps", "gyro z dps");
        } else {
            const char *l[] = {"The motion sensor", "did not start"};
            message("Logger", l, 2, C_ERR);
        }
    }
    if (s_cfg.on[G_MIC]) {
        s->mic_buf = malloc(1024 * sizeof(int16_t));
        if (s->mic_buf && tools_audio_open(&s->mic, false, 16000, "Logger")) {
            s->c_mic = add_col(s, "sound_dBFS", "sound dBFS");
        }
    }
    if (s_cfg.grove == GROVE_ENV) {
        i2c_master_bus_config_t bc = {.i2c_port = 1, .sda_io_num = BOARD_GROVE_G2, .scl_io_num = BOARD_GROVE_G1,
                                      .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                      .flags.enable_internal_pullup = 1};
        if (i2c_new_master_bus(&bc, &s->grove) == ESP_OK) {
            s->sht = grove_dev(s, 0x44);
            if (s->sht) {
                float t, h;
                s->sht_model = sht_read(s, 3, &t, &h) ? 3 : sht_read(s, 4, &t, &h) ? 4 : 0;
            }
            s->bmp = grove_dev(s, 0x76);
            if (!s->bmp) {
                s->bmp = grove_dev(s, 0x77);
            }
            if (s->bmp && !bmp_init(s)) {
                i2c_master_bus_rm_device(s->bmp);
                s->bmp = NULL;
            }
        }
        if (s->sht_model) {
            s->c_env_t = add_col(s, "env_temp_C", "temp C");
            s->c_env_h = add_col(s, "env_humidity_pct", "humidity %");
        } else if (s->bmp) {
            s->c_env_t = add_col(s, "env_temp_C", "temp C");
        }
        if (s->bmp) {
            s->c_env_p = add_col(s, "env_pressure_hPa", "pressure hPa");
        }
        if (!s->sht_model && !s->bmp) {
            const char *l[] = {"No ENV unit on the Grove", "port (SHT3x / SHT4x / BMP280)"};
            message("Logger", l, 2, C_WARN);
        }
    } else if (s_cfg.grove == GROVE_VOLTS) {
        s->c_g1 = add_col(s, "grove_g1_V", "G1 V");
        add_col(s, "grove_g2_V", "G2 V");
    }
    if (s_cfg.on[G_WIFI]) {
        s->c_wifi = add_col(s, "wifi_dBm", "Wi-Fi dBm");
    }
    if (!s->n) {
        const char *l[] = {"Nothing to log", "", "Turn on a sensor first"};
        message("Logger", l, 3, C_WARN);
        return false;
    }
    return true;
}

static void sens_close(sens_t *s)
{
    if (s->imu) {
        tools_wr8(s->imu, 0x7D, 0x00);
        i2c_master_bus_rm_device(s->imu);
    }
    if (s->mic.ch || s->mic.codec) {
        tools_audio_close(&s->mic);
    }
    free(s->mic_buf);
    if (s->sht) {
        i2c_master_bus_rm_device(s->sht);
    }
    if (s->bmp) {
        i2c_master_bus_rm_device(s->bmp);
    }
    if (s->grove) {
        i2c_del_master_bus(s->grove);
        gpio_reset_pin(BOARD_GROVE_G1);
        gpio_reset_pin(BOARD_GROVE_G2);
    }
}

static void set(sens_t *s, int c, float v, bool ok)
{
    if (c >= 0) {
        s->col[c].v = v;
        s->col[c].ok = ok && isfinite(v);
    }
}

static void sens_read(sens_t *s)
{
    if (s->c_bat >= 0) {
        pf_battery_t b;
        pf_board_battery(&b);
        set(s, s->c_bat, b.mv / 1000.0f, b.present);
        set(s, s->c_bat + 1, b.pct, b.present);
    }
    if (s->c_chip >= 0) {
        float t = ui_chip_temp();
        set(s, s->c_chip, t, t > -100);
    }
    if (s->c_imu >= 0) {
        int16_t a[3] = {0}, g[3] = {0};
        bool ok = tools_rd(s->imu, 0x0C, (uint8_t *)a, 6) && tools_rd(s->imu, 0x12, (uint8_t *)g, 6);
        for (int i = 0; i < 3; i++) {
            set(s, s->c_imu + i, a[i] * 8.0f / 32768, ok);
            set(s, s->c_imu + 3 + i, g[i] * 2000.0f / 32768, ok);
        }
    }
    if (s->c_mic >= 0) {
        size_t got = 0;
        bool ok = i2s_channel_read(s->mic.ch, s->mic_buf, 1024 * sizeof(int16_t), &got, 200) == ESP_OK;
        set(s, s->c_mic, tools_rms_db(s->mic_buf, got / sizeof(int16_t), NULL), ok && got);
    }
    if (s->c_env_t >= 0) {
        float t = 0, h = 0, pt = 0, p = 0;
        bool sok = s->sht_model && sht_read(s, s->sht_model, &t, &h);
        bool bok = s->bmp && bmp_read(s, &pt, &p);
        if (s->sht_model) {
            set(s, s->c_env_t, t, sok);
            set(s, s->c_env_h, h, sok);
        } else {
            set(s, s->c_env_t, pt, bok);
        }
        if (s->c_env_p >= 0) {
            set(s, s->c_env_p, p, bok);
        }
    } else if (s->c_env_p >= 0) {
        float pt, p;
        bool bok = bmp_read(s, &pt, &p);
        set(s, s->c_env_p, p, bok);
    }
    if (s->c_g1 >= 0) {
        int mv = 0;
        bool ok = pf_board_adc_mv(BOARD_GROVE_G1, &mv) == ESP_OK;
        set(s, s->c_g1, mv / 1000.0f, ok);
        ok = pf_board_adc_mv(BOARD_GROVE_G2, &mv) == ESP_OK;
        set(s, s->c_g1 + 1, mv / 1000.0f, ok);
    }
    if (s->c_wifi >= 0) {
        wifi_ap_record_t ap;
        bool ok = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
        set(s, s->c_wifi, ok ? ap.rssi : 0, ok);
    }
    for (int i = 0; i < s->n; i++) {
        col_t *c = &s->col[i];
        if (c->nh == HIST) {
            memmove(c->hist, c->hist + 1, sizeof(float) * (HIST - 1));
            c->nh--;
        }
        c->hist[c->nh++] = c->ok ? c->v : NAN;
    }
}

/* ---------- screen while logging ---------- */

#define GR_X 0
#define GR_Y 40
#define GR_W 240
#define GR_H 64

typedef struct {
    int16_t y[GR_W];                /* the line's row in each column, -1: no value */
    uint16_t bg, grid, line;
} graph_ctx_t;

static void graph_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const graph_ctx_t *g = ctx;
    for (int l = 0; l < lines; l++) {
        int y = y0 + l - GR_Y;
        uint16_t *row = buf + l * PF_UI_W;
        bool grid = y == 0 || y == GR_H - 1 || y == GR_H / 2;
        for (int x = 0; x < GR_W; x++) {
            int a = g->y[x], b = x ? g->y[x - 1] : a;
            if (b < 0) {
                b = a;
            }
            int top = a < b ? a : b, bot = a < b ? b : a;
            row[GR_X + x] = a >= 0 && y >= top && y <= bot ? g->line : grid && x % 4 == 0 ? g->grid : g->bg;
        }
    }
}

/* the kept points stretched over the width (newest at the right edge) */
static void graph_draw(const col_t *c)
{
    static graph_ctx_t g;
    g.bg = pf_ui_px(C_BG), g.grid = pf_ui_px(C_SEL_BG), g.line = pf_ui_px(C_ACCENT);
    float lo = INFINITY, hi = -INFINITY;
    for (int i = 0; i < c->nh; i++) {
        if (!isnan(c->hist[i])) {
            lo = fminf(lo, c->hist[i]);
            hi = fmaxf(hi, c->hist[i]);
        }
    }
    bool any = isfinite(lo);
    if (!any) {
        lo = 0, hi = 1;
    }
    if (hi - lo < 1e-6f) {
        float m = fabsf(lo) * 0.05f + 0.5f;
        lo -= m, hi += m;
    }
    for (int x = 0; x < GR_W; x++) {
        g.y[x] = -1;
        if (c->nh < 1) {
            continue;
        }
        float f = c->nh == 1 ? 0 : (float)x * (c->nh - 1) / (GR_W - 1);
        int i = (int)f;
        float v = c->hist[i];
        if (i + 1 < c->nh && !isnan(v) && !isnan(c->hist[i + 1])) {
            v += (c->hist[i + 1] - v) * (f - i);
        }
        if (!isnan(v)) {
            g.y[x] = GR_H - 2 - (int)((v - lo) / (hi - lo) * (GR_H - 4) + 0.5f);
        }
    }
    pf_ui_render(GR_Y, GR_H, graph_cb, &g);
    char l[PF_UI_COLS + 1] = "";
    if (any) {
        snprintf(l, sizeof(l), "%.4g..%.4g", lo, hi);
    }
    /* the range: right of the file name, above the graph */
    pf_ui_fill(PF_UI_W / 2, 2 * PF_UI_ROW_H + 1, PF_UI_W / 2, 10, C_BG);
    pf_ui_text_aa(PF_UI_W - strlen(l) * pf_font_xs.w, 2 * PF_UI_ROW_H + 1, &pf_font_xs, C_DIM, C_BG, l);
}

static void fmt_val(char *out, size_t n, const col_t *c)
{
    if (!c->ok) {
        snprintf(out, n, "-");
    } else {
        snprintf(out, n, "%.4g", c->v);
    }
}

static void run_screen(sens_t *s, FILE *f, const char *fname)
{
    int every = EVERY_MS[s_cfg.every], sel = 0;
    int64_t t0 = esp_timer_get_time(), next = t0, last_sync = t0;
    uint32_t rows = 0;
    bool sd_err = false;
    title("Logger");
    clear_body();
    hint(" Up/Down: graph   Enter: stop");
    pf_power_hold(true);
    pf_kbd_flush();
    while (1) {
        int64_t now = esp_timer_get_time();
        if (now >= next) {
            sens_read(s);
            double ts = (now - t0) / 1e6;
            char clk[12] = "";
            time_t wall = time(NULL);
            if (wall >= TIME_SET) {
                struct tm tm;
                localtime_r(&wall, &tm);
                strftime(clk, sizeof(clk), "%H:%M:%S", &tm);
            }
            int w = fprintf(f, every < 1000 ? "%.2f,%s" : "%.0f,%s", ts, clk);
            for (int i = 0; i < s->n; i++) {
                char v[16];
                fmt_val(v, sizeof(v), &s->col[i]);
                w = w < 0 ? w : fprintf(f, ",%s", s->col[i].ok ? v : "");
            }
            w = w < 0 ? w : fputc('\n', f);
            if (w < 0) {
                sd_err = true;
            }
            rows++;
            if (now - last_sync > 5000000) {
                fflush(f);
                fsync(fileno(f));
                last_sync = now;
            }
            next += every * 1000LL;
            if (next < now) {
                next = now + every * 1000LL;     /* a slow sensor: skip, don't pile up */
            }
            /* the screen */
            int secs = (now - t0) / 1000000;
            char l[PF_UI_COLS + 1], v[16];
            snprintf(l, sizeof(l), "  %s %d:%02d:%02d  %lu rows", sd_err ? "SD ERROR" : "REC", secs / 3600,
                     secs / 60 % 60, secs % 60, (unsigned long)rows);
            pf_ui_line(ROW_FIRST, sd_err ? C_ERR : C_FG, C_BG, l);
            if (!sd_err) {
                pf_ui_fill(4, ROW_FIRST * PF_UI_ROW_H + 3, 6, 6, C_ERR);    /* the red dot */
            }
            snprintf(l, sizeof(l), " %.19s", fname);
            pf_ui_text_aa(0, 2 * PF_UI_ROW_H + 1, &pf_font_xs, C_DIM, C_BG, l);
            fmt_val(v, sizeof(v), &s->col[sel]);
            snprintf(l, sizeof(l), " %s %s", s->col[sel].label, v);
            pf_ui_line(9, C_ACCENT, C_BG, l);
            graph_draw(&s->col[sel]);
        }
        pf_key_t k;
        int64_t wait = (next - esp_timer_get_time()) / 1000;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(wait < 1 ? 1 : wait > 100 ? 100 : wait))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            title("Logger");
            clear_body();
            hint(" Up/Down: graph   Enter: stop");
            next = esp_timer_get_time();
            continue;
        }
        if (k.key == PF_KEY_UP || k.key == PF_KEY_DOWN) {
            sel = ui_wrap(sel, k.key == PF_KEY_UP ? -1 : 1, s->n);
            graph_draw(&s->col[sel]);
            char l[PF_UI_COLS + 1], v[16];
            fmt_val(v, sizeof(v), &s->col[sel]);
            snprintf(l, sizeof(l), " %s %s", s->col[sel].label, v);
            pf_ui_line(9, C_ACCENT, C_BG, l);
        } else if (k.key == PF_KEY_ENTER || k.key == PF_KEY_ESC || k.key == PF_KEY_G0 || k.key == '`') {
            break;
        }
    }
    pf_power_hold(false);
    fflush(f);
    fsync(fileno(f));
    char l1[40], l2[40];
    snprintf(l1, sizeof(l1), "%lu rows saved", (unsigned long)rows);
    snprintf(l2, sizeof(l2), "logs/%.24s", fname);
    const char *l[] = {l1, l2, "", "Open it in the WebIDE", "to see the graphs"};
    message("Logger", l, 5, sd_err ? C_ERR : C_OK);
}

static FILE *open_file(const sens_t *s, char *name, size_t n)
{
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(LOG_DIR, 0775);
    time_t now = time(NULL);
    char path[96];
    if (now >= TIME_SET) {
        struct tm t;
        localtime_r(&now, &t);
        strftime(name, n, "%Y%m%d-%H%M%S.csv", &t);
    } else {
        struct stat st;
        for (int i = 1; i < 10000; i++) {
            snprintf(name, n, "log-%04d.csv", i);
            snprintf(path, sizeof(path), LOG_DIR "/%s", name);
            if (stat(path, &st) != 0) {
                break;
            }
        }
    }
    snprintf(path, sizeof(path), LOG_DIR "/%s", name);
    FILE *f = fopen(path, "w");
    if (!f) {
        return NULL;
    }
    fprintf(f, "t_s,time");
    for (int i = 0; i < s->n; i++) {
        fprintf(f, ",%s", s->col[i].name);
    }
    fputc('\n', f);
    return f;
}

static void start_logging(void)
{
    if (!ui_ctx()->sd_ok) {
        const char *l[] = {"No SD card"};
        message("Logger", l, 1, C_ERR);
        return;
    }
    title("Logger");
    clear_body();
    status(C_WARN, "Starting the sensors...");
    sens_t *s = calloc(1, sizeof(sens_t));
    if (!s) {
        return;
    }
    if (sens_open(s)) {
        char name[32];
        FILE *f = open_file(s, name, sizeof(name));
        if (f) {
            run_screen(s, f, name);
            fclose(f);
        } else {
            const char *l[] = {"Cannot write to", "CardputerIDE/logs", strerror(errno)};
            message("Logger", l, 3, C_ERR);
        }
    }
    sens_close(s);
    free(s);
}

/* ---------- setup ---------- */

static const char *const G_LABEL[G_N] = {"Battery", "Chip temperature", "Motion (6 axes)", "Sound level", "Wi-Fi signal"};

void logger_screen(void)
{
    cfg_load();
    int sel = 0;
    while (1) {
        static char rows[G_N + 4][PF_UI_COLS + 1];
        const char *items[G_N + 5];
        int n = 0;
        for (int i = 0; i < G_N; i++) {
            ui_row(rows[n], sizeof(rows[n]), ROW_PICK, G_LABEL[i], s_cfg.on[i] ? "on" : "off");
            items[n] = rows[n];
            n++;
        }
        ui_row(rows[n], sizeof(rows[n]), ROW_PICK, "Grove port", GROVE_NAME[s_cfg.grove]);
        items[n] = rows[n];
        n++;
        ui_row(rows[n], sizeof(rows[n]), ROW_PICK, "Every", EVERY_NAME[s_cfg.every]);
        items[n] = rows[n];
        n++;
        ui_row(rows[n], sizeof(rows[n]), ROW_GO, "Start logging", "");
        items[n] = rows[n];
        n++;
        ui_row(rows[n], sizeof(rows[n]), ROW_GO, "Saved logs", "");
        items[n] = rows[n];
        n++;
        int r = list_menu("Logger", items, n, &sel, " Enter: change / open   Esc", NULL);
        if (r < 0) {
            return;
        }
        int d = ui_list_dir();
        if (r < G_N) {
            s_cfg.on[r] = !s_cfg.on[r];
        } else if (r == G_N) {
            s_cfg.grove = ui_wrap(s_cfg.grove, d, GROVE_N);
        } else if (r == G_N + 1) {
            s_cfg.every = ui_wrap(s_cfg.every, d, N_EVERY);
        } else if (r == G_N + 2) {
            start_logging();
        } else {
            mkdir("/sdcard/CardputerIDE", 0775);
            mkdir(LOG_DIR, 0775);
            files_open(LOG_DIR);
        }
        cfg_save();
    }
}
