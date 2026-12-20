/*
 * Tools > Ports > Voltmeter: six ADC inputs (Grove G1, G2 and the top header
 * G3..G6) read 10 times a second.
 *
 * Each input has a divider ratio for voltages above the 3.1 V the pin takes
 * (100k / 33k in front of the pin = 4.03, kept in NVS). Shown per input: now,
 * min, max and average since the last reset. Enter opens one input with a graph
 * of the last 24 s. L logs every input once a second to a CSV file on the SD card.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "nvs.h"
#include "board_pins.h"
#include "pf_board.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define VN        6
#define HIST      240               /* one per pixel column: 24 s at 10 per second */
#define PERIOD_MS 100
#define PIN_MAX   3100              /* what the pin can measure (mV) */
#define LOG_DIR   "/sdcard/CardputerIDE/logs"

static const int VPIN[VN] = {BOARD_GROVE_G1, BOARD_GROVE_G2, BOARD_EXT_G3,
                             BOARD_EXT_G4, BOARD_EXT_SPI_CS, BOARD_EXT_G6};
static const char *const VNAME[VN] = {"G1", "G2", "G3", "G4", "G5", "G6"};

typedef struct {
    int ratio_m;                    /* divider ratio x 1000 */
    int now, pin;                   /* scaled mV, pin mV (-1: read failed) */
    int lo, hi;
    int64_t sum;
    int cnt;
    int hist[HIST];
    int hn, hi_at;                  /* samples kept, next slot */
} vch_t;

typedef struct {
    vch_t ch[VN];
    FILE *log;
    char log_name[24];
    int64_t log_t0, log_next;
    int log_rows;
} volt_t;

/* ---- settings ---- */

static void ratio_key(int i, char *k, size_t n) { snprintf(k, n, "vr_%s", VNAME[i]); }

static void load_ratios(volt_t *v)
{
    nvs_handle_t h;
    bool ok = nvs_open("cide", NVS_READONLY, &h) == ESP_OK;
    for (int i = 0; i < VN; i++) {
        uint32_t r = 1000;
        char k[12];
        ratio_key(i, k, sizeof(k));
        if (ok) {
            nvs_get_u32(h, k, &r);
        }
        v->ch[i].ratio_m = r >= 100 && r <= 100000 ? (int)r : 1000;
    }
    if (ok) {
        nvs_close(h);
    }
}

static void save_ratio(int i, int r)
{
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
        char k[12];
        ratio_key(i, k, sizeof(k));
        nvs_set_u32(h, k, (uint32_t)r);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---- sampling ---- */

static void reset_stats(volt_t *v, int only)
{
    for (int i = 0; i < VN; i++) {
        if (only >= 0 && i != only) {
            continue;
        }
        vch_t *c = &v->ch[i];
        c->lo = INT32_MAX;
        c->hi = INT32_MIN;
        c->sum = 0;
        c->cnt = 0;
        c->hn = 0;
        c->hi_at = 0;
    }
}

static void sample(volt_t *v)
{
    for (int i = 0; i < VN; i++) {
        vch_t *c = &v->ch[i];
        int mv;
        if (pf_board_adc_mv(VPIN[i], &mv) != ESP_OK) {
            c->pin = -1;
            continue;
        }
        c->pin = mv;
        c->now = (int)((int64_t)mv * c->ratio_m / 1000);
        c->lo = c->now < c->lo ? c->now : c->lo;
        c->hi = c->now > c->hi ? c->now : c->hi;
        c->sum += c->now;
        c->cnt++;
        c->hist[c->hi_at] = c->now;
        c->hi_at = (c->hi_at + 1) % HIST;
        c->hn = c->hn < HIST ? c->hn + 1 : HIST;
    }
}

/* "1.234 V" / "12.34 V" / "123.4 V" */
static void fmt_v(char *out, size_t n, int mv, bool unit)
{
    const char *u = unit ? " V" : "";
    int a = mv < 0 ? -mv : mv;
    const char *sg = mv < 0 ? "-" : "";
    if (a < 10000) {
        snprintf(out, n, "%s%d.%03d%s", sg, a / 1000, a % 1000, u);
    } else if (a < 100000) {
        snprintf(out, n, "%s%d.%02d%s", sg, a / 1000, a % 1000 / 10, u);
    } else {
        snprintf(out, n, "%s%d.%d%s", sg, a / 1000, a % 1000 / 100, u);
    }
}

/* ---- CSV log ---- */

static void log_stop(volt_t *v)
{
    if (v->log) {
        fclose(v->log);
        v->log = NULL;
    }
}

static bool log_start(volt_t *v)
{
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(LOG_DIR, 0775);
    char path[64];
    struct stat st;
    for (int num = 1; num < 1000; num++) {
        snprintf(v->log_name, sizeof(v->log_name), "volt_%03d.csv", num);
        snprintf(path, sizeof(path), LOG_DIR "/%s", v->log_name);
        if (stat(path, &st) != 0) {
            v->log = fopen(path, "w");
            break;
        }
    }
    if (!v->log) {
        return false;
    }
    fprintf(v->log, "time_s");
    for (int i = 0; i < VN; i++) {
        fprintf(v->log, ",%s_V", VNAME[i]);
    }
    fprintf(v->log, "\n");
    v->log_t0 = esp_timer_get_time();
    v->log_next = v->log_t0;
    v->log_rows = 0;
    return true;
}

static void log_tick(volt_t *v)
{
    int64_t now = esp_timer_get_time();
    if (!v->log || now < v->log_next) {
        return;
    }
    v->log_next += 1000000;
    fprintf(v->log, "%lld", (long long)((now - v->log_t0) / 1000000));
    for (int i = 0; i < VN; i++) {
        char s[16];
        if (v->ch[i].pin < 0) {
            s[0] = '\0';
        } else {
            fmt_v(s, sizeof(s), v->ch[i].now, false);
        }
        fprintf(v->log, ",%s", s);
    }
    fprintf(v->log, "\n");
    if (++v->log_rows % 10 == 0) {
        fflush(v->log);             /* at most 10 s lost if the card is pulled */
    }
}

static void log_toggle(volt_t *v)
{
    if (v->log) {
        log_stop(v);
        return;
    }
    if (!log_start(v)) {
        const char *l[] = {"Could not create the log file", "", "Is the SD card in?"};
        message("Voltmeter", l, 3, C_ERR);
    }
}

static void log_line(volt_t *v, int row)
{
    char l[PF_UI_COLS + 1];
    if (v->log) {
        snprintf(l, sizeof(l), " Log: %s  %d s", v->log_name, v->log_rows);
        pf_ui_line(row, C_OK, C_BG, l);
    } else {
        pf_ui_line(row, C_DIM, C_BG, " Log: off");
    }
}

/* divider ratio: typed as a number ("4.03"); 1 = straight to the pin */
static void edit_ratio(volt_t *v, int i)
{
    char buf[12], ttl[24];
    snprintf(buf, sizeof(buf), "%d.%03d", v->ch[i].ratio_m / 1000, v->ch[i].ratio_m % 1000);
    snprintf(ttl, sizeof(ttl), "Voltmeter: %s", VNAME[i]);
    if (!text_input(ttl, "Divider ratio (1 = direct)", buf, sizeof(buf), false)) {
        return;
    }
    double r = atof(buf);
    if (r < 0.1 || r > 100.0) {
        const char *l[] = {"Use a number from 0.1 to 100", "", "100k over 33k = 4.03"};
        message("Voltmeter", l, 3, C_WARN);
        return;
    }
    v->ch[i].ratio_m = (int)lround(r * 1000);
    save_ratio(i, v->ch[i].ratio_m);
    reset_stats(v, i);
}

/* ---- one input: big value, stats, graph ---- */

typedef struct {
    const vch_t *c;
    int lo, hi;
} graph_ctx_t;

#define G_Y  62
#define G_H  44

static void graph_draw(uint16_t *buf, int y0, int lines, void *vctx)
{
    const graph_ctx_t *g = vctx;
    const uint16_t bg = pf_ui_px(C_TILE), fg = pf_ui_px(C_OK), mid = pf_ui_px(C_TILE_EDGE);
    for (int i = 0; i < PF_UI_W * lines; i++) {
        buf[i] = bg;
    }
    const int ymid = G_Y + G_H / 2;
    if (ymid >= y0 && ymid < y0 + lines) {
        for (int x = 0; x < PF_UI_W; x += 4) {
            buf[(ymid - y0) * PF_UI_W + x] = mid;
        }
    }
    const vch_t *c = g->c;
    int span = g->hi - g->lo;
    int prev = -1;
    for (int k = 0; k < c->hn; k++) {
        int v = c->hist[(c->hi_at - c->hn + k + HIST) % HIST];
        int y = G_Y + G_H - 2 - (int)((int64_t)(v - g->lo) * (G_H - 4) / span);
        int x = PF_UI_W - c->hn + k;
        int a = prev < 0 ? y : prev, b = y;
        if (a > b) {
            int t = a; a = b; b = t;
        }
        for (int yy = a; yy <= b; yy++) {
            if (yy >= y0 && yy < y0 + lines) {
                buf[(yy - y0) * PF_UI_W + x] = fg;
            }
        }
        prev = y;
    }
}

static void detail(volt_t *v, int i)
{
    vch_t *c = &v->ch[i];
    char ttl[24];
    snprintf(ttl, sizeof(ttl), "Voltmeter: %s", VNAME[i]);
    title(ttl);
    clear_body();
    hint(" r:reset s:ratio l:log Esc");
    pf_kbd_flush();
    int64_t next = 0;
    while (1) {
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(10))) {
            if (k_back(&k) || k.key == PF_KEY_G0) {
                return;
            } else if (k.key == 'r') {
                reset_stats(v, i);
            } else if (k.key == 's') {
                edit_ratio(v, i);
                title(ttl);
                clear_body();
                hint(" r:reset s:ratio l:log Esc");
            } else if (k.key == 'l') {
                log_toggle(v);
                title(ttl);
                clear_body();
                hint(" r:reset s:ratio l:log Esc");
            }
            next = 0;
        }
        int64_t now = esp_timer_get_time();
        if (now < next) {
            continue;
        }
        next = now + PERIOD_MS * 1000;
        sample(v);
        log_tick(v);

        char s[24], l[PF_UI_COLS + 1], a[12], b[12], m[12];
        pf_ui_fill(0, PF_UI_ROW_H + 2, PF_UI_W, 22, C_BG);
        if (c->pin < 0) {
            pf_ui_text_center(PF_UI_ROW_H + 4, &pf_font_l, C_ERR, C_BG, "no reading");
        } else {
            fmt_v(s, sizeof(s), c->now, true);
            pf_ui_text_center(PF_UI_ROW_H + 4, &pf_font_l, c->pin >= PIN_MAX - 100 ? C_WARN : PF_WHITE, C_BG, s);
        }
        if (c->cnt) {
            fmt_v(a, sizeof(a), c->lo, false);
            fmt_v(m, sizeof(m), (int)(c->sum / c->cnt), false);
            fmt_v(b, sizeof(b), c->hi, false);
            snprintf(l, sizeof(l), " min %s avg %s max %s", a, m, b);
        } else {
            l[0] = '\0';
        }
        pf_ui_line(3, C_FG, C_BG, l);
        if (c->ratio_m != 1000) {
            fmt_v(a, sizeof(a), c->pin < 0 ? 0 : c->pin, true);
            snprintf(l, sizeof(l), " ratio %d.%03d   pin %s%s", c->ratio_m / 1000, c->ratio_m % 1000, a,
                     c->pin >= PIN_MAX - 100 ? " !" : "");
        } else {
            snprintf(l, sizeof(l), " direct (3.1 V max)%s", c->pin >= PIN_MAX - 100 ? "  over range!" : "");
        }
        pf_ui_line(4, c->pin >= PIN_MAX - 100 ? C_WARN : C_DIM, C_BG, l);
        log_line(v, ROW_HINT - 1);

        /* graph: auto range over what is shown, at least 50 mV (scaled) tall */
        graph_ctx_t g = {.c = c, .lo = INT32_MAX, .hi = INT32_MIN};
        for (int n = 0; n < c->hn; n++) {
            int x = c->hist[n];
            g.lo = x < g.lo ? x : g.lo;
            g.hi = x > g.hi ? x : g.hi;
        }
        if (!c->hn) {
            g.lo = 0;
            g.hi = 1000;
        }
        if (g.hi - g.lo < 50) {
            int mid = (g.hi + g.lo) / 2;
            g.lo = mid - 25;
            g.hi = mid + 25;
        }
        pf_ui_render(G_Y, G_H, graph_draw, &g);
        fmt_v(a, sizeof(a), g.hi, false);
        fmt_v(b, sizeof(b), g.lo, false);
        pf_ui_text_aa(2, G_Y + 1, &pf_font_s, C_DIM, C_TILE, a);
        pf_ui_text_aa(2, G_Y + G_H - 13, &pf_font_s, C_DIM, C_TILE, b);
    }
}

/* ---- all inputs ---- */

static void overview_draw(volt_t *v, int sel)
{
    pf_ui_line(ROW_FIRST, C_DIM, C_BG, "    Now       min ~ max");
    for (int i = 0; i < VN; i++) {
        const vch_t *c = &v->ch[i];
        char l[PF_UI_COLS + 1], now[16], a[12], b[12];
        if (c->pin < 0) {
            snprintf(now, sizeof(now), "--");
        } else {
            fmt_v(now, sizeof(now), c->now, true);
        }
        if (c->cnt) {
            fmt_v(a, sizeof(a), c->lo, false);
            fmt_v(b, sizeof(b), c->hi, false);
        } else {
            a[0] = b[0] = '\0';
        }
        snprintf(l, sizeof(l), " %-3s%-9s%s%s%s%s", VNAME[i], now, c->ratio_m != 1000 ? "*" : " ",
                 a, c->cnt ? "~" : "", b);
        bool on = i == sel;
        uint16_t fg = c->pin >= PIN_MAX - 100 ? C_WARN : on ? PF_WHITE : C_FG;
        pf_ui_line(ROW_FIRST + 1 + i, fg, on ? C_SEL_BG : C_BG, l);
        if (on) {
            pf_ui_fill(0, (ROW_FIRST + 1 + i) * PF_UI_ROW_H + 1, 3, PF_UI_ROW_H - 2, C_ACCENT);
        }
    }
    pf_ui_line(ROW_FIRST + 1 + VN, C_DIM, C_BG, " r reset  s ratio(*)  l log");
    log_line(v, ROW_STATUS);
}

void tool_volt(void)
{
    volt_t *v = calloc(1, sizeof(volt_t));
    if (!v) {
        const char *l[] = {"Not enough memory"};
        message("Voltmeter", l, 1, C_ERR);
        return;
    }
    load_ratios(v);
    reset_stats(v, -1);
    static int sel = 0;
    bool redraw_all = true;
    int64_t next = 0;
    while (1) {
        if (redraw_all) {
            title("Voltmeter");
            clear_body();
            hint(" Enter: graph   Esc: back");
            pf_kbd_flush();
            redraw_all = false;
            next = 0;
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(10))) {
            if (k_back(&k) || k.key == PF_KEY_G0) {
                break;
            } else if (k_up(&k)) {
                sel = (sel + VN - 1) % VN;
            } else if (k_down(&k)) {
                sel = (sel + 1) % VN;
            } else if (k_enter(&k)) {
                detail(v, sel);
                redraw_all = true;
            } else if (k.key == 'r') {
                reset_stats(v, -1);
            } else if (k.key == 's') {
                edit_ratio(v, sel);
                redraw_all = true;
            } else if (k.key == 'l') {
                log_toggle(v);
                redraw_all = true;
            }
            next = 0;
            continue;
        }
        int64_t now = esp_timer_get_time();
        if (now < next) {
            continue;
        }
        next = now + PERIOD_MS * 1000;
        sample(v);
        log_tick(v);
        overview_draw(v, sel);
    }
    log_stop(v);
    for (int i = 0; i < VN; i++) {
        gpio_reset_pin(VPIN[i]);
    }
    free(v);
}
