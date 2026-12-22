/*
 * Calculator (home screen): calculators by purpose, picked from tiles.
 *
 *   Calc         type an expression, Enter (calc_expr.c): functions, variables, SI suffixes
 *   Programmer   64-bit integers in hex / dec / oct / bin, bit operators, 8-64 bit width
 *   Electronics  Ohm's law, LED resistor, voltage divider, resistor colours, RC, battery life
 *   Units        length, weight, temperature, area, volume, speed, data, pressure, time
 *   Everyday     percent, split a bill, tax, dates
 *   Graph        y = f(x) on the screen
 *
 * The form calculators share one engine: rows of values; type into a row, Enter sets it,
 * Del clears it, and whatever can be worked out from the rest is shown in green.
 * History, variables, settings and the last values stay on the SD card
 * (CardputerIDE/calc), so they survive a reboot.
 */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "calc_expr.h"
#include "icons.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define CALC_DIR "/sdcard/CardputerIDE/calc"
#define HIST_MAX 50
#define LINE_MAX_ 96
#define C_GREEN C_OK

/* ================= saved state: CardputerIDE/calc/state.txt, key=value lines ================= */

#define ST_MAX 160
typedef struct {
    char k[28];
    char v[LINE_MAX_];
} kv_t;
static kv_t *s_st;
static int s_nst;

static void st_load(void)
{
    s_nst = 0;
    if (!s_st) {
        s_st = calloc(ST_MAX, sizeof(kv_t));
    }
    FILE *f = s_st && ui_ctx()->sd_ok ? fopen(CALC_DIR "/state.txt", "r") : NULL;
    if (!f) {
        return;
    }
    char line[160];
    while (s_nst < ST_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || eq == line) {
            continue;
        }
        *eq = 0;
        strlcpy(s_st[s_nst].k, line, sizeof(s_st[0].k));
        strlcpy(s_st[s_nst].v, eq + 1, sizeof(s_st[0].v));
        s_nst++;
    }
    fclose(f);
}

static const char *st_get(const char *k, const char *def)
{
    for (int i = 0; s_st && i < s_nst; i++) {
        if (!strcmp(s_st[i].k, k)) {
            return s_st[i].v;
        }
    }
    return def;
}

static void st_set(const char *k, const char *v)
{
    if (!s_st) {
        return;
    }
    for (int i = 0; i < s_nst; i++) {
        if (!strcmp(s_st[i].k, k)) {
            if (v) {
                strlcpy(s_st[i].v, v, sizeof(s_st[0].v));
            } else {
                s_st[i] = s_st[--s_nst];
            }
            return;
        }
    }
    if (v && s_nst < ST_MAX) {
        strlcpy(s_st[s_nst].k, k, sizeof(s_st[0].k));
        strlcpy(s_st[s_nst].v, v, sizeof(s_st[0].v));
        s_nst++;
    }
}

static void st_setd(const char *k, double v)
{
    char b[32];
    snprintf(b, sizeof(b), "%.17g", v);
    st_set(k, b);
}

static double st_getd(const char *k, double def)
{
    const char *v = st_get(k, NULL);
    return v ? strtod(v, NULL) : def;
}

static void st_save(void)
{
    if (!s_st || !ui_ctx()->sd_ok) {
        return;
    }
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(CALC_DIR, 0775);
    FILE *f = fopen(CALC_DIR "/state.txt", "w");
    if (!f) {
        return;
    }
    for (int i = 0; i < s_nst; i++) {
        fprintf(f, "%s=%s\n", s_st[i].k, s_st[i].v);
    }
    fclose(f);
}

/* ================= history files: one entry a line ================= */

typedef struct {
    char (*line)[LINE_MAX_];
    int n;
} hist_t;

static void hist_load(hist_t *h, const char *file)
{
    h->line = calloc(HIST_MAX, LINE_MAX_);
    h->n = 0;
    char path[64];
    snprintf(path, sizeof(path), CALC_DIR "/%s", file);
    FILE *f = h->line && ui_ctx()->sd_ok ? fopen(path, "r") : NULL;
    if (!f) {
        return;
    }
    char b[LINE_MAX_ * 2];
    while (fgets(b, sizeof(b), f)) {
        b[strcspn(b, "\r\n")] = 0;
        if (!b[0]) {
            continue;
        }
        if (h->n == HIST_MAX) {
            memmove(h->line[0], h->line[1], (HIST_MAX - 1) * LINE_MAX_);
            h->n--;
        }
        strlcpy(h->line[h->n++], b, LINE_MAX_);
    }
    fclose(f);
}

static void hist_add(hist_t *h, const char *s)
{
    if (!h->line) {
        return;
    }
    if (h->n == HIST_MAX) {
        memmove(h->line[0], h->line[1], (HIST_MAX - 1) * LINE_MAX_);
        h->n--;
    }
    strlcpy(h->line[h->n++], s, LINE_MAX_);
}

static void hist_save_free(hist_t *h, const char *file)
{
    if (h->line && ui_ctx()->sd_ok) {
        mkdir("/sdcard/CardputerIDE", 0775);
        mkdir(CALC_DIR, 0775);
        char path[64];
        snprintf(path, sizeof(path), CALC_DIR "/%s", file);
        FILE *f = fopen(path, "w");
        if (f) {
            for (int i = 0; i < h->n; i++) {
                fprintf(f, "%s\n", h->line[i]);
            }
            fclose(f);
        }
    }
    free(h->line);
    h->line = NULL;
    h->n = 0;
}

/* ================= a one-line editor ================= */

typedef struct {
    char b[LINE_MAX_];
    int len, cur;
} ed_t;

static void ed_set(ed_t *e, const char *s)
{
    strlcpy(e->b, s, sizeof(e->b));
    e->len = e->cur = strlen(e->b);
}

/* true: the text changed or the cursor moved */
static bool ed_key(ed_t *e, const pf_key_t *k)
{
    int c = k->key;
    if (c >= 0x20 && c < 0x7F && !(k->mods & (PF_MOD_CTRL | PF_MOD_OPT))) {
        if (e->len >= (int)sizeof(e->b) - 1) {
            return false;
        }
        memmove(e->b + e->cur + 1, e->b + e->cur, e->len - e->cur + 1);
        e->b[e->cur++] = (char)c;
        e->len++;
        return true;
    }
    switch (c) {
    case PF_KEY_BACKSPACE:
        if (!e->cur) {
            return false;
        }
        memmove(e->b + e->cur - 1, e->b + e->cur, e->len - e->cur + 1);
        e->cur--;
        e->len--;
        return true;
    case PF_KEY_DELETE:
        if (e->cur == e->len) {
            return false;
        }
        memmove(e->b + e->cur, e->b + e->cur + 1, e->len - e->cur);
        e->len--;
        return true;
    case PF_KEY_LEFT:
        if (e->cur > 0) {
            e->cur--;
        }
        return true;
    case PF_KEY_RIGHT:
        if (e->cur < e->len) {
            e->cur++;
        }
        return true;
    default:
        return false;
    }
}

/* the text at (x, y) in `cols` columns, scrolled so the cursor shows */
static void ed_draw(const ed_t *e, int x, int y, int cols, uint16_t fg, uint16_t bg)
{
    int first = e->cur - cols + 1 > 0 ? e->cur - cols + 1 : 0;
    char vis[PF_UI_COLS + 1];
    int n = 0;
    for (int i = first; i < first + cols && n < PF_UI_COLS; i++) {
        vis[n++] = i < e->len ? e->b[i] : ' ';
    }
    vis[n] = 0;
    pf_ui_text(x, y, 1, fg, bg, vis);
    char cc[2] = {e->cur < e->len ? e->b[e->cur] : ' ', 0};
    pf_ui_text(x + (e->cur - first) * 8, y, 1, bg, C_ACCENT, cc);
}

static int row_y(int row)
{
    return row * PF_UI_ROW_H;
}

static void text_right(int row, uint16_t fg, uint16_t bg, const char *s)
{
    int n = strlen(s);
    if (n > PF_UI_COLS) {
        s += n - PF_UI_COLS;
        n = PF_UI_COLS;
    }
    pf_ui_text(PF_UI_W - n * 8, row_y(row), 1, fg, bg, s);
}

/* ================= Calc ================= */

static calc_ctx_t s_cx;

static void cx_load(void)
{
    memset(&s_cx, 0, sizeof(s_cx));
    s_cx.deg = atoi(st_get("deg", "1"));
    s_cx.ans = st_getd("ans", 0);
    for (int i = 0; i < s_nst; i++) {
        if (!strncmp(s_st[i].k, "var.", 4) && s_cx.nvars < CALC_VARS) {
            strlcpy(s_cx.var[s_cx.nvars].name, s_st[i].k + 4, CALC_NAME_LEN);
            s_cx.var[s_cx.nvars++].v = strtod(s_st[i].v, NULL);
        }
    }
}

static void cx_store(void)
{
    st_set("deg", s_cx.deg ? "1" : "0");
    st_setd("ans", s_cx.ans);
    for (int i = s_nst - 1; i >= 0; i--) {
        if (!strncmp(s_st[i].k, "var.", 4)) {
            s_st[i] = s_st[--s_nst];
        }
    }
    for (int i = 0; i < s_cx.nvars; i++) {
        char k[28];
        snprintf(k, sizeof(k), "var.%s", s_cx.var[i].name);
        st_setd(k, s_cx.var[i].v);
    }
}

static void fmt_calc(double v, bool si, char *out, size_t n)
{
    if (si) {
        calc_fmt_si(v, out, n);
    } else {
        calc_fmt(v, out, n);
    }
}

static void calc_help(void)
{
    const char *l[] = {"+ - * / % ^ !  ( )  2pi  3(1+2)",
                       "sin cos tan asin acos atan",
                       "atan2 sqrt cbrt abs ln log",
                       "log2 exp floor ceil round",
                       "min max pow hypot  pi e ans",
                       "4.7k 10m 2.2u 1e-3 0xff 0b101",
                       "r = 2.2k  then  pi*r^2",
                       "+-*/ first: goes on from ans"};
    message("Calc: help", l, 8, C_INFO);
}

static void calc_vars(void)
{
    const char *l[CALC_VARS + 1];
    char b[CALC_VARS + 1][PF_UI_COLS + 1];
    int n = 0;
    char v[24];
    calc_fmt(s_cx.ans, v, sizeof(v));
    snprintf(b[n], sizeof(b[0]), "ans = %.22s", v);
    l[n] = b[n];
    n++;
    for (int i = 0; i < s_cx.nvars && n < 8; i++) {
        calc_fmt(s_cx.var[i].v, v, sizeof(v));
        snprintf(b[n], sizeof(b[0]), "%.10s = %.17s", s_cx.var[i].name, v);
        l[n] = b[n];
        n++;
    }
    message("Calc: variables", l, n, C_INFO);
}

static void calc_screen(void)
{
    hist_t h;
    hist_load(&h, "history.txt");
    cx_load();
    bool si = atoi(st_get("si", "0"));
    ed_t e = {0};
    int browse = -1;                 /* history index being recalled */
    char msg[PF_UI_COLS + 1] = " Tab: angles, format, help";
    uint16_t msg_c = C_DIM;
    bool redraw = true;
    pf_kbd_flush();
    while (1) {
        if (redraw) {
            char t[PF_UI_COLS + 1];
            snprintf(t, sizeof(t), "Calc  %s%s", s_cx.deg ? "DEG" : "RAD", si ? "  SI" : "");
            title(t);
            clear_body();
            hint(" Enter: =   fn+; fn+. history");
            /* the last 5 results, newest at the bottom */
            for (int i = 0; i < 5; i++) {
                int idx = h.n - 5 + i;
                if (idx < 0) {
                    continue;
                }
                char ex[LINE_MAX_], *tab;
                strlcpy(ex, h.line[idx], sizeof(ex));
                tab = strchr(ex, '\t');
                const char *res = tab ? tab + 1 : "";
                if (tab) {
                    *tab = 0;
                }
                char row[PF_UI_COLS + 1];
                int rl = strlen(res);
                snprintf(row, sizeof(row), "%-.*s", PF_UI_COLS - rl - 3 > 0 ? PF_UI_COLS - rl - 3 : 0, ex);
                pf_ui_line(ROW_FIRST + i, C_DIM, C_BG, row);
                char r2[PF_UI_COLS + 2];
                snprintf(r2, sizeof(r2), "= %s", res);
                text_right(ROW_FIRST + i, C_FG, C_BG, r2);
            }
            redraw = false;
        }
        /* live result of what is typed */
        calc_result_t r;
        pf_ui_fill(0, row_y(6), PF_UI_W, 24, C_BG);
        if (e.len) {
            if (calc_peek(&s_cx, e.b, &r)) {
                char v[40];
                fmt_calc(r.v, si, v, sizeof(v));
                int w = strlen(v) * 12;
                pf_ui_text_aa(w < PF_UI_W ? PF_UI_W - w - 2 : 0, row_y(6) + 2, &pf_font_l, C_GREEN, C_BG, v);
            } else if (strcmp(r.err, "incomplete") && strcmp(r.err, "empty")) {
                text_right(6, C_DIM, C_BG, r.err);
            }
        } else {
            char v[40];
            fmt_calc(s_cx.ans, si, v, sizeof(v));
            int w = strlen(v) * 12;
            pf_ui_text_aa(w < PF_UI_W ? PF_UI_W - w - 2 : 0, row_y(6) + 2, &pf_font_l, C_DIM, C_BG, v);
        }
        pf_ui_fill(0, row_y(8), PF_UI_W, PF_UI_ROW_H, C_FIELD);
        pf_ui_text(0, row_y(8), 1, C_ACCENT, C_FIELD, ">");
        ed_draw(&e, 8, row_y(8), PF_UI_COLS - 1, C_FG, C_FIELD);
        pf_ui_line(ROW_STATUS, msg_c, C_BG, msg);

        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(1000))) {
            draw_sys_icons(false);
            continue;
        }
        msg[0] = 0;
        if (k.key == PF_KEY_G0 || (k.key == PF_KEY_ESC && !e.len)) {
            break;
        }
        if (k.key == PF_KEY_ESC) {
            ed_set(&e, "");
            browse = -1;
            continue;
        }
        if (k.key == PF_KEY_ENTER) {
            if (!e.len) {
                continue;
            }
            if (calc_eval(&s_cx, e.b, &r)) {
                char v[40], line[LINE_MAX_];
                fmt_calc(r.v, si, v, sizeof(v));
                snprintf(line, sizeof(line), "%.*s\t%s", LINE_MAX_ - 42, e.b, v);
                hist_add(&h, line);
                if (r.assigned[0]) {
                    snprintf(msg, sizeof(msg), " saved as %.20s", r.assigned);
                    msg_c = C_INFO;
                }
                ed_set(&e, "");
                browse = -1;
                redraw = true;
            } else {
                snprintf(msg, sizeof(msg), " %.20s (col %d)", r.err, r.err_pos + 1);
                msg_c = C_ERR;
                e.cur = r.err_pos < e.len ? r.err_pos : e.len;
            }
            continue;
        }
        if (k.key == PF_KEY_UP || k.key == PF_KEY_DOWN) {
            if (!h.n) {
                continue;
            }
            browse = browse < 0 ? (k.key == PF_KEY_UP ? h.n - 1 : -1)
                                : browse + (k.key == PF_KEY_UP ? -1 : 1);
            if (browse < 0 && k.key == PF_KEY_UP) {
                browse = 0;
            }
            if (browse >= h.n) {
                browse = -1;
            }
            char ex[LINE_MAX_];
            strlcpy(ex, browse >= 0 ? h.line[browse] : "", sizeof(ex));
            ex[strcspn(ex, "\t")] = 0;
            ed_set(&e, ex);
            continue;
        }
        if (k.key == PF_KEY_TAB) {
            static int sel;
            char r0[PF_UI_COLS + 1], r1[PF_UI_COLS + 1];
            ui_row(r0, sizeof(r0), ROW_PICK, "Angles", s_cx.deg ? "Degrees" : "Radians");
            ui_row(r1, sizeof(r1), ROW_PICK, "Results", si ? "SI (4.7k)" : "Normal");
            const char *items[] = {r0, r1, "Variables", "Clear history", "Help"};
            int pick = list_menu("Calc", items, 5, &sel, " Enter: select  Esc: back", NULL);
            if (pick == 0) {
                s_cx.deg = !s_cx.deg;
            } else if (pick == 1) {
                si = !si;
            } else if (pick == 2) {
                calc_vars();
            } else if (pick == 3 && confirm("Calc", "Clear the history?", NULL)) {
                h.n = 0;
            } else if (pick == 4) {
                calc_help();
            }
            redraw = true;
            continue;
        }
        /* an operator on an empty line goes on from the last result */
        if (!e.len && k.key < 0x7F && strchr("+-*/^%!", k.key) && k.key && h.n) {
            ed_set(&e, "ans");
        }
        if (ed_key(&e, &k)) {
            browse = -1;
        }
    }
    cx_store();
    st_set("si", si ? "1" : "0");
    st_save();
    hist_save_free(&h, "history.txt");
}

/* ================= Programmer ================= */

static void prog_screen(void)
{
    hist_t h;
    hist_load(&h, "programmer.txt");
    calc_ctx_t c = {.integer = true};
    c.bits = atoi(st_get("prog.bits", "32"));
    if (c.bits != 8 && c.bits != 16 && c.bits != 32 && c.bits != 64) {
        c.bits = 32;
    }
    c.is_signed = atoi(st_get("prog.signed", "0"));
    c.ians = (int64_t)strtoll(st_get("prog.ans", "0"), NULL, 10);
    ed_t e = {0};
    int browse = -1;
    char msg[PF_UI_COLS + 1] = "";
    bool redraw = true;
    pf_kbd_flush();
    while (1) {
        if (redraw) {
            char t[PF_UI_COLS + 1];
            snprintf(t, sizeof(t), "Programmer  %d-bit %s", c.bits, c.is_signed ? "signed" : "unsigned");
            title(t);
            clear_body();
            hint(" Tab: width/sign   &|^~ << >>");
            redraw = false;
        }
        calc_result_t r;
        bool live = e.len && calc_peek(&c, e.b, &r);
        int64_t v = live ? r.i : c.ians;
        uint16_t col = live ? C_GREEN : C_FG;
        uint64_t m = c.bits >= 64 ? ~0ULL : (1ULL << c.bits) - 1, u = (uint64_t)v & m;
        char b[PF_UI_COLS + 8];
        pf_ui_line(ROW_FIRST, C_DIM, C_BG, "HEX");
        snprintf(b, sizeof(b), "0x%llX", (unsigned long long)u);
        text_right(ROW_FIRST, col, C_BG, b);
        pf_ui_line(ROW_FIRST + 1, C_DIM, C_BG, "DEC");
        if (c.is_signed) {
            snprintf(b, sizeof(b), "%lld", (long long)v);
        } else {
            snprintf(b, sizeof(b), "%llu", (unsigned long long)u);
        }
        text_right(ROW_FIRST + 1, col, C_BG, b);
        pf_ui_line(ROW_FIRST + 2, C_DIM, C_BG, "OCT");
        snprintf(b, sizeof(b), "0o%llo", (unsigned long long)u);
        text_right(ROW_FIRST + 2, col, C_BG, b);
        /* bits, 16 a row, high first: "31 0000 0000 0000 0000" */
        int lines = c.bits / 16 ? c.bits / 16 : 1;
        for (int ln = 0; ln < 4; ln++) {
            if (ln >= lines) {
                pf_ui_line(ROW_FIRST + 3 + ln, C_DIM, C_BG, "");
                continue;
            }
            int hi = c.bits - 1 - ln * 16, n = c.bits < 16 ? c.bits : 16;
            char s[PF_UI_COLS + 1];
            int k = snprintf(s, sizeof(s), "%2d ", hi);
            for (int i = 0; i < n; i++) {
                s[k++] = (u >> (hi - i)) & 1 ? '1' : '0';
                if (i % 4 == 3 && i < n - 1) {
                    s[k++] = ' ';
                }
            }
            s[k] = 0;
            pf_ui_line(ROW_FIRST + 3 + ln, C_FG, C_BG, "");
            pf_ui_text(0, row_y(ROW_FIRST + 3 + ln), 1, C_DIM, C_BG, s);
            pf_ui_text(24, row_y(ROW_FIRST + 3 + ln), 1, col, C_BG, s + 3);
        }
        pf_ui_fill(0, row_y(8), PF_UI_W, PF_UI_ROW_H, C_FIELD);
        pf_ui_text(0, row_y(8), 1, C_ACCENT, C_FIELD, ">");
        ed_draw(&e, 8, row_y(8), PF_UI_COLS - 1, C_FG, C_FIELD);
        pf_ui_line(ROW_STATUS, C_ERR, C_BG, msg);

        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(1000))) {
            draw_sys_icons(false);
            continue;
        }
        msg[0] = 0;
        if (k.key == PF_KEY_G0 || (k.key == PF_KEY_ESC && !e.len)) {
            break;
        }
        if (k.key == PF_KEY_ESC) {
            ed_set(&e, "");
            continue;
        }
        if (k.key == PF_KEY_ENTER) {
            if (!e.len) {
                continue;
            }
            if (calc_eval(&c, e.b, &r)) {
                hist_add(&h, e.b);
                ed_set(&e, "");
                browse = -1;
            } else {
                snprintf(msg, sizeof(msg), " %.20s (col %d)", r.err, r.err_pos + 1);
                e.cur = r.err_pos < e.len ? r.err_pos : e.len;
            }
            continue;
        }
        if (k.key == PF_KEY_UP || k.key == PF_KEY_DOWN) {
            if (!h.n) {
                continue;
            }
            browse = browse < 0 ? (k.key == PF_KEY_UP ? h.n - 1 : -1) : browse + (k.key == PF_KEY_UP ? -1 : 1);
            if (browse < 0 && k.key == PF_KEY_UP) {
                browse = 0;
            }
            if (browse >= h.n) {
                browse = -1;
            }
            ed_set(&e, browse >= 0 ? h.line[browse] : "");
            continue;
        }
        if (k.key == PF_KEY_TAB) {
            static int sel;
            char r0[PF_UI_COLS + 1], r1[PF_UI_COLS + 1], w[8];
            snprintf(w, sizeof(w), "%d bit", c.bits);
            ui_row(r0, sizeof(r0), ROW_PICK, "Width", w);
            ui_row(r1, sizeof(r1), ROW_PICK, "Numbers", c.is_signed ? "Signed" : "Unsigned");
            const char *items[] = {r0, r1, "Clear history"};
            int pick = list_menu("Programmer", items, 3, &sel, " Enter: select  Esc: back", NULL);
            if (pick == 0) {
                static const int W[] = {8, 16, 32, 64};
                int i = 0;
                while (i < 4 && W[i] != c.bits) {
                    i++;
                }
                c.bits = W[ui_wrap(i, ui_list_dir(), 4)];
            } else if (pick == 1) {
                c.is_signed = !c.is_signed;
            } else if (pick == 2 && confirm("Programmer", "Clear the history?", NULL)) {
                h.n = 0;
            }
            calc_result_t z;
            calc_ctx_t keep = c;
            keep.integer = true;
            char a[24];
            snprintf(a, sizeof(a), "%lld", (long long)c.ians);
            if (calc_peek(&keep, a, &z)) {
                c.ians = z.i;           /* recut to the new width / sign */
            }
            redraw = true;
            continue;
        }
        if (!e.len && k.key < 0x7F && k.key && strchr("+-*/%&|^<>", k.key) && h.n) {
            ed_set(&e, "ans");
        }
        if (ed_key(&e, &k)) {
            browse = -1;
        }
    }
    char b[8], a[24];
    snprintf(b, sizeof(b), "%d", c.bits);
    st_set("prog.bits", b);
    st_set("prog.signed", c.is_signed ? "1" : "0");
    snprintf(a, sizeof(a), "%lld", (long long)c.ians);
    st_set("prog.ans", a);
    st_save();
    hist_save_free(&h, "programmer.txt");
}

/* ================= form calculators ================= */

enum { F_NUM, F_PICK, F_OUT, F_TEXT };
enum { FMT_SI, FMT_MONEY, FMT_PLAIN };

typedef struct {
    uint8_t type;
    const char *label;
    const char *unit;                /* after a number */
    const char *const *opts;         /* F_PICK */
    uint8_t nopts;
    bool hide;
    /* state */
    bool has;                        /* typed in */
    bool calc;                       /* worked out */
    double v;
    int pick;
    char text[28];                   /* F_TEXT input, F_OUT result */
    uint16_t color;                  /* F_OUT: 0 = green */
} ff_t;

typedef struct form {
    const char *id;                  /* key prefix in state.txt */
    const char *title;
    ff_t *f;
    int n;
    int fmt;
    int last;                        /* the row set last */
    char note[PF_UI_COLS + 1];
    uint16_t note_c;
    void (*compute)(struct form *);
    void (*extra)(struct form *);    /* draws on top (resistor bands) */
} form_t;

static void fnum(ff_t *f, char *out, size_t n, int fmt)
{
    if (fmt == FMT_MONEY) {
        calc_fmt_money(f->v, out, n);
    } else if (fmt == FMT_SI) {
        calc_fmt_si(f->v, out, n);
    } else {
        snprintf(out, n, "%.8g", f->v);
    }
}

static void set_out(ff_t *f, const char *s, uint16_t color)
{
    strlcpy(f->text, s, sizeof(f->text));
    f->color = color;
}

static void set_calc(ff_t *f, double v)
{
    f->v = v;
    f->calc = true;
}

static bool known(const ff_t *f)
{
    return f->has || f->calc;
}

static void note(form_t *fm, uint16_t c, const char *s)
{
    strlcpy(fm->note, s, sizeof(fm->note));
    fm->note_c = c;
}

static void form_load(form_t *fm)
{
    char k[28];
    for (int i = 0; i < fm->n; i++) {
        ff_t *f = &fm->f[i];
        snprintf(k, sizeof(k), "%s.%d", fm->id, i);
        const char *v = st_get(k, NULL);
        if (!v) {
            continue;
        }
        if (f->type == F_NUM) {
            if (*v) {
                f->v = strtod(v, NULL);
                f->has = true;
            } else {
                f->has = false;           /* cleared on purpose: no default */
            }
        } else if (f->type == F_PICK) {
            f->pick = atoi(v);
        } else if (f->type == F_TEXT) {
            strlcpy(f->text, v, sizeof(f->text));
        }
    }
}

static void form_store(form_t *fm)
{
    char k[28], b[32];
    for (int i = 0; i < fm->n; i++) {
        ff_t *f = &fm->f[i];
        snprintf(k, sizeof(k), "%s.%d", fm->id, i);
        if (f->type == F_NUM) {
            if (f->has) {
                st_setd(k, f->v);
            } else {
                st_set(k, "");
            }
        } else if (f->type == F_PICK) {
            snprintf(b, sizeof(b), "%d", f->pick);
            st_set(k, b);
        } else if (f->type == F_TEXT) {
            st_set(k, f->text);
        }
    }
}

static void form_run(form_t *fm)
{
    form_load(fm);
    int sel = 0, top = 0;
    bool editing = false;
    ed_t e = {0};
    fm->last = -1;
    while (sel < fm->n && (fm->f[sel].type == F_OUT || fm->f[sel].hide)) {
        sel++;
    }
    pf_kbd_flush();
    bool recompute = true;
    while (1) {
        if (recompute) {
            for (int i = 0; i < fm->n; i++) {
                fm->f[i].calc = false;
                if (fm->f[i].type == F_OUT) {
                    fm->f[i].text[0] = 0;
                    fm->f[i].color = 0;
                }
            }
            fm->note[0] = 0;
            fm->compute(fm);
            recompute = false;
        }
        /* the visible rows (hidden ones skipped) */
        int vis[40], nv = 0;
        for (int i = 0; i < fm->n && nv < 40; i++) {
            if (!fm->f[i].hide) {
                vis[nv++] = i;
            }
        }
        int sv = 0;
        for (int i = 0; i < nv; i++) {
            if (vis[i] == sel) {
                sv = i;
            }
        }
        if (sv < top) {
            top = sv;
        }
        if (sv >= top + LIST_ROWS) {
            top = sv - LIST_ROWS + 1;
        }
        title(fm->title);
        for (int r = 0; r < LIST_ROWS; r++) {
            int row = ROW_FIRST + r;
            if (top + r >= nv) {
                pf_ui_line(row, C_FG, C_BG, "");
                continue;
            }
            ff_t *f = &fm->f[vis[top + r]];
            bool on = vis[top + r] == sel;
            uint16_t bg = on ? C_SEL_BG : C_BG;
            char line[PF_UI_COLS + 1];
            snprintf(line, sizeof(line), "%c%-.15s", on ? '>' : ' ', f->label);
            pf_ui_line(row, f->type == F_OUT ? C_DIM : C_FG, bg, line);
            if (on && editing) {
                pf_ui_fill(128, row_y(row), PF_UI_W - 128, PF_UI_ROW_H, C_FIELD);
                ed_draw(&e, 128, row_y(row), (PF_UI_W - 128) / 8, C_FG, C_FIELD);
                continue;
            }
            char v[40] = "";
            uint16_t c = C_FG;
            if (f->type == F_NUM) {
                if (known(f)) {
                    char num[28];
                    fnum(f, num, sizeof(num), fm->fmt);
                    snprintf(v, sizeof(v), "%s%s%s", num, f->unit && *f->unit ? " " : "", f->unit ? f->unit : "");
                    c = f->calc ? C_GREEN : C_FG;
                } else {
                    snprintf(v, sizeof(v), "-%s%s", f->unit && *f->unit ? " " : "", f->unit ? f->unit : "");
                    c = C_DIM;
                }
            } else if (f->type == F_PICK) {
                snprintf(v, sizeof(v), "< %s >", f->nopts ? f->opts[f->pick % f->nopts] : "");
                c = C_INFO;
            } else if (f->type == F_TEXT) {
                strlcpy(v, f->text[0] ? f->text : "-", sizeof(v));
                c = f->text[0] ? C_FG : C_DIM;
            } else {
                strlcpy(v, f->text, sizeof(v));
                c = f->color ? f->color : C_GREEN;
            }
            text_right(row, c, bg, v);
        }
        pf_ui_line(ROW_STATUS, fm->note_c ? fm->note_c : C_DIM, C_BG, fm->note);
        hint(editing ? " Enter: set  Esc: cancel" : " Type a value  Del: clear  Esc: back");
        if (fm->extra) {
            fm->extra(fm);
        }

        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(1000))) {
            draw_sys_icons(false);
            continue;
        }
        ff_t *f = &fm->f[sel];
        if (editing) {
            if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
                editing = false;
            } else if (k.key == PF_KEY_ENTER) {
                editing = false;
                if (f->type == F_TEXT) {
                    strlcpy(f->text, e.b, sizeof(f->text));
                    fm->last = sel;
                    recompute = true;
                } else if (!e.len) {
                    f->has = false;
                    recompute = true;
                } else {
                    double v;
                    if (calc_number(e.b, &v)) {
                        f->v = v;
                        f->has = true;
                        fm->last = sel;
                        recompute = true;
                    } else {
                        note(fm, C_ERR, " Not a number (4.7k, 10m, 1/3)");
                    }
                }
            } else {
                ed_key(&e, &k);
            }
            continue;
        }
        if (k.key == PF_KEY_G0 || k.key == PF_KEY_ESC || k.key == '`') {
            break;
        }
        int d = (k.key == PF_KEY_UP || k.key == ';') ? -1 : (k.key == PF_KEY_DOWN || (k.key == '.' && f->type != F_NUM)) ? 1 : 0;
        if (k.key == '.' && f->type == F_NUM) {
            d = 0;                       /* ".5" starts a number */
        }
        if (d) {
            if (sv + d >= 0 && sv + d < nv) {
                sel = vis[sv + d];
            }
            continue;
        }
        if (f->type == F_PICK && (k.key == PF_KEY_ENTER || k.key == PF_KEY_RIGHT || k.key == '/' ||
                                  k.key == PF_KEY_LEFT || k.key == ',' || k.key == ' ')) {
            int dir = (k.key == PF_KEY_LEFT || k.key == ',') ? -1 : 1;
            f->pick = ui_wrap(f->pick, dir, f->nopts);
            fm->last = sel;
            recompute = true;
            continue;
        }
        if ((f->type == F_NUM || f->type == F_TEXT) && (k.key == PF_KEY_BACKSPACE || k.key == PF_KEY_DELETE)) {
            f->has = false;
            f->text[0] = 0;
            recompute = true;
            continue;
        }
        if ((f->type == F_NUM || f->type == F_TEXT) && (k.key == PF_KEY_ENTER ||
                                                         (k.key > 0x20 && k.key < 0x7F && !(k.mods & PF_MOD_CTRL)))) {
            editing = true;
            if (k.key == PF_KEY_ENTER) {      /* edit what is there */
                char cur[28] = "";
                if (f->type == F_TEXT) {
                    strlcpy(cur, f->text, sizeof(cur));
                } else if (f->has) {
                    snprintf(cur, sizeof(cur), "%.10g", f->v);
                }
                ed_set(&e, cur);
            } else {
                ed_set(&e, "");
                ed_key(&e, &k);
            }
            continue;
        }
    }
    form_store(fm);
    st_save();
}

/* ---------- electronics ---------- */

static const double E12[] = {1.0, 1.2, 1.5, 1.8, 2.2, 2.7, 3.3, 3.9, 4.7, 5.6, 6.8, 8.2};
static const double E24[] = {1.0, 1.1, 1.2, 1.3, 1.5, 1.6, 1.8, 2.0, 2.2, 2.4, 2.7, 3.0,
                             3.3, 3.6, 3.9, 4.3, 4.7, 5.1, 5.6, 6.2, 6.8, 7.5, 8.2, 9.1};

/* the smallest standard value >= x */
static double e_up(double x, const double *s, int n)
{
    if (x <= 0) {
        return 0;
    }
    double dec = pow(10, floor(log10(x)));
    double m = x / dec;
    for (int i = 0; i < n; i++) {
        if (s[i] >= m * (1 - 1e-9)) {
            return s[i] * dec;
        }
    }
    return 10 * dec;
}

static const char *watts(double p)
{
    return p <= 0.125 * 0.6 ? "1/8 W" : p <= 0.25 * 0.6 ? "1/4 W" : p <= 0.5 * 0.6 ? "1/2 W" : p <= 0.6 ? "1 W" : p <= 1.2 ? "2 W" : "5 W+";
}

static void c_ohm(form_t *fm)
{
    ff_t *V = &fm->f[0], *I = &fm->f[1], *R = &fm->f[2], *P = &fm->f[3];
    int n = V->has + I->has + R->has + P->has;
    if (n < 2) {
        note(fm, C_DIM, " Type any two of V, I, R, P");
        return;
    }
    if (n > 2) {
        note(fm, C_WARN, " Two are enough: Del clears one");
        return;
    }
    double v = V->v, i = I->v, r = R->v, p = P->v;
    if (V->has && I->has) {
        r = v / i;
        p = v * i;
    } else if (V->has && R->has) {
        i = v / r;
        p = v * i;
    } else if (V->has && P->has) {
        i = p / v;
        r = v / i;
    } else if (I->has && R->has) {
        v = i * r;
        p = v * i;
    } else if (I->has && P->has) {
        v = p / i;
        r = v / i;
    } else {
        v = sqrt(p * r);
        i = v / r;
    }
    if (!isfinite(v) || !isfinite(i) || !isfinite(r) || !isfinite(p)) {
        note(fm, C_ERR, " Can't work that out (zero?)");
        return;
    }
    if (!V->has) set_calc(V, v);
    if (!I->has) set_calc(I, i);
    if (!R->has) set_calc(R, r);
    if (!P->has) set_calc(P, p);
    note(fm, C_DIM, " V = I x R    P = V x I");
}

static void c_led(form_t *fm)
{
    ff_t *vs = &fm->f[0], *vf = &fm->f[1], *i = &fm->f[2];
    if (!vs->has || !vf->has || !i->has) {
        note(fm, C_DIM, " Supply, LED voltage and current");
        return;
    }
    if (vs->v <= vf->v) {
        note(fm, C_ERR, " The supply must be above the LED's Vf");
        return;
    }
    if (i->v <= 0) {
        note(fm, C_ERR, " The current must be above 0");
        return;
    }
    double r = (vs->v - vf->v) / i->v, r12 = e_up(r, E12, 12), r24 = e_up(r, E24, 24);
    double p = (vs->v - vf->v) * (vs->v - vf->v) / r12;
    char b[28], s[16];
    calc_fmt_si(r, s, sizeof(s));
    snprintf(b, sizeof(b), "%s ohm", s);
    set_out(&fm->f[3], b, 0);
    calc_fmt_si(r12, s, sizeof(s));
    snprintf(b, sizeof(b), "%s ohm", s);
    set_out(&fm->f[4], b, 0);
    calc_fmt_si(r24, s, sizeof(s));
    snprintf(b, sizeof(b), "%s ohm", s);
    set_out(&fm->f[5], b, 0);
    calc_fmt_si((vs->v - vf->v) / r12, s, sizeof(s));
    snprintf(b, sizeof(b), "%sA", s);
    set_out(&fm->f[6], b, 0);
    calc_fmt_si(p, s, sizeof(s));
    snprintf(b, sizeof(b), "%sW (%s)", s, watts(p));
    set_out(&fm->f[7], b, 0);
    note(fm, C_DIM, " Red ~2.0V, green/blue/white ~3.0V");
}

static void c_divider(form_t *fm)
{
    ff_t *vi = &fm->f[0], *r1 = &fm->f[1], *r2 = &fm->f[2], *vo = &fm->f[3];
    int n = vi->has + r1->has + r2->has + vo->has;
    if (n < 3) {
        note(fm, C_DIM, " Type any three: Vout = Vin R2/(R1+R2)");
        return;
    }
    if (n > 3) {
        note(fm, C_WARN, " Three are enough: Del clears one");
        return;
    }
    if (!vo->has) {
        set_calc(vo, vi->v * r2->v / (r1->v + r2->v));
    } else if (!vi->has) {
        set_calc(vi, vo->v * (r1->v + r2->v) / r2->v);
    } else if (!r1->has) {
        set_calc(r1, r2->v * (vi->v - vo->v) / vo->v);
    } else {
        set_calc(r2, r1->v * vo->v / (vi->v - vo->v));
    }
    if (r1->v <= 0 || r2->v <= 0 || vo->v > vi->v || !isfinite(r1->v + r2->v + vi->v + vo->v)) {
        note(fm, C_ERR, " No divider gives that");
        return;
    }
    char b[28], s[16];
    calc_fmt_si(vi->v / (r1->v + r2->v), s, sizeof(s));
    snprintf(b, sizeof(b), "%sA", s);
    set_out(&fm->f[4], b, 0);
    if (!r1->has || !r2->has) {
        ff_t *x = !r1->has ? r1 : r2;
        calc_fmt_si(e_up(x->v, E24, 24), s, sizeof(s));
        snprintf(b, sizeof(b), "%s ohm", s);
        set_out(&fm->f[5], b, 0);
        fm->f[5].label = !r1->has ? "R1 (E24, up)" : "R2 (E24, up)";
    } else {
        set_out(&fm->f[5], "-", C_DIM);
        fm->f[5].label = "Standard value";
    }
}

static const char *const COLORS[] = {"black", "brown", "red", "orange", "yellow", "green", "blue", "violet", "grey", "white"};
static const char *const MULTS[] = {"silver x0.01", "gold x0.1", "black x1", "brown x10", "red x100", "orange x1k",
                                    "yellow x10k", "green x100k", "blue x1M", "violet x10M", "grey x100M", "white x1G"};
static const char *const TOLS[] = {"brown 1%", "red 2%", "green 0.5%", "blue 0.25%", "violet 0.1%", "gold 5%", "silver 10%", "none 20%"};
static const char *const BANDS[] = {"4 bands", "5 bands"};
static const uint16_t COLOR_PX[] = {PF_RGB(20, 20, 20), PF_RGB(140, 80, 30), PF_RGB(230, 40, 40), PF_RGB(255, 140, 0),
                                    PF_RGB(250, 220, 40), PF_RGB(40, 180, 60), PF_RGB(50, 100, 240), PF_RGB(160, 70, 220),
                                    PF_RGB(140, 140, 140), PF_RGB(250, 250, 250)};
static const uint16_t MULT_PX[] = {PF_RGB(200, 200, 210), PF_RGB(212, 175, 55)};
static const uint16_t TOL_PX[] = {PF_RGB(140, 80, 30), PF_RGB(230, 40, 40), PF_RGB(40, 180, 60), PF_RGB(50, 100, 240),
                                  PF_RGB(160, 70, 220), PF_RGB(212, 175, 55), PF_RGB(200, 200, 210), PF_RGB(205, 180, 140)};

static void c_colors(form_t *fm)
{
    ff_t *nb = &fm->f[0], *b1 = &fm->f[1], *b2 = &fm->f[2], *b3 = &fm->f[3], *mu = &fm->f[4], *val = &fm->f[6];
    bool five = nb->pick == 1;
    b3->hide = !five;
    int nd = five ? 3 : 2;
    if (fm->last == 6 && val->has) {
        /* value -> bands */
        double v = val->v;
        if (v <= 0) {
            note(fm, C_ERR, " The value must be above 0");
            return;
        }
        int e = (int)floor(log10(v)) - (nd - 1);
        long m = lround(v / pow(10, e));
        if (m >= (nd == 2 ? 100 : 1000)) {
            m /= 10;
            e++;
        }
        if (e < -2 || e > 9) {
            note(fm, C_ERR, " Out of the colour code's range");
            return;
        }
        int dg[3] = {0, 0, 0};
        for (int i = nd - 1; i >= 0; i--) {
            dg[i] = m % 10;
            m /= 10;
        }
        b1->pick = dg[0];
        b2->pick = dg[1];
        b3->pick = dg[2];
        mu->pick = e + 2;
        double back = 0;
        for (int i = 0; i < nd; i++) {
            back = back * 10 + dg[i];
        }
        back *= pow(10, e);
        if (fabs(back - v) > v * 1e-6) {
            char s[16], b[PF_UI_COLS + 1];
            calc_fmt_si(back, s, sizeof(s));
            snprintf(b, sizeof(b), " Nearest code: %s ohm", s);
            note(fm, C_WARN, b);
        }
        val->has = false;                 /* shown as worked out from now */
        set_calc(val, back);
        fm->last = -1;
        return;
    }
    double v = b1->pick * 10 + b2->pick;
    if (five) {
        v = v * 10 + b3->pick;
    }
    v *= pow(10, mu->pick - 2);
    val->has = false;
    set_calc(val, v);
    note(fm, C_DIM, " Or type a value: the bands follow");
}

static void x_colors(form_t *fm)
{
    /* a resistor in the status row: body, then the bands */
    bool five = fm->f[0].pick == 1;
    int y = row_y(ROW_STATUS) + 1, h = PF_UI_ROW_H - 2;
    if (fm->note[0] && fm->note_c != C_DIM) {
        return;                           /* the note matters more */
    }
    pf_ui_fill(0, y - 1, PF_UI_W, PF_UI_ROW_H, C_BG);
    pf_ui_fill(60, y + h / 2 - 1, 120, 2, PF_RGB(170, 170, 170));
    pf_ui_fill(84, y, 72, h, PF_RGB(220, 190, 140));
    int x = 90;
    uint16_t bands[5];
    int nb = 0;
    bands[nb++] = COLOR_PX[fm->f[1].pick % 10];
    bands[nb++] = COLOR_PX[fm->f[2].pick % 10];
    if (five) {
        bands[nb++] = COLOR_PX[fm->f[3].pick % 10];
    }
    int mp = fm->f[4].pick;
    bands[nb++] = mp < 2 ? MULT_PX[mp] : COLOR_PX[(mp - 2) % 10];
    for (int i = 0; i < nb; i++, x += 10) {
        pf_ui_fill(x, y, 6, h, bands[i]);
    }
    pf_ui_fill(146, y, 6, h, TOL_PX[fm->f[5].pick % 8]);
}

static void c_rc(form_t *fm)
{
    ff_t *r = &fm->f[0], *c = &fm->f[1], *f = &fm->f[2];
    int n = r->has + c->has + f->has;
    if (n < 2) {
        note(fm, C_DIM, " Any two of R, C, f = 1/(2 pi R C)");
        return;
    }
    if (n > 2) {
        note(fm, C_WARN, " Two are enough: Del clears one");
        return;
    }
    if (!f->has) {
        set_calc(f, 1 / (2 * M_PI * r->v * c->v));
    } else if (!c->has) {
        set_calc(c, 1 / (2 * M_PI * r->v * f->v));
    } else {
        set_calc(r, 1 / (2 * M_PI * c->v * f->v));
    }
    char b[28], s[16];
    double tau = r->v * c->v;
    calc_fmt_si(tau, s, sizeof(s));
    snprintf(b, sizeof(b), "%ss", s);
    set_out(&fm->f[3], b, 0);
    calc_fmt_si(5 * tau, s, sizeof(s));
    snprintf(b, sizeof(b), "%ss", s);
    set_out(&fm->f[4], b, 0);
}

static void c_battery(form_t *fm)
{
    ff_t *cap = &fm->f[0], *cur = &fm->f[1], *eff = &fm->f[2];
    if (!cap->has || !cur->has || cur->v <= 0) {
        note(fm, C_DIM, " Capacity and the average current");
        return;
    }
    double e = eff->has ? eff->v / 100 : 1;
    double hrs = cap->v / cur->v * e;
    char b[28];
    snprintf(b, sizeof(b), "%.1f h", hrs);
    set_out(&fm->f[3], b, 0);
    snprintf(b, sizeof(b), "%.1f days", hrs / 24);
    set_out(&fm->f[4], b, 0);
    note(fm, C_DIM, " Efficiency: what the circuit gets");
}

/* ---------- units ---------- */

typedef struct {
    const char *name;
    double f;                         /* in the category's base unit */
} unit_t;
static const unit_t U_LEN[] = {{"m", 1}, {"km", 1000}, {"cm", .01}, {"mm", .001}, {"in", .0254}, {"ft", .3048},
                               {"yd", .9144}, {"mi", 1609.344}, {"nmi", 1852}};
static const unit_t U_MASS[] = {{"kg", 1}, {"g", .001}, {"mg", 1e-6}, {"t", 1000}, {"lb", .45359237}, {"oz", .028349523125}};
static const unit_t U_TEMP[] = {{"C", 0}, {"F", 0}, {"K", 0}};
static const unit_t U_AREA[] = {{"m2", 1}, {"km2", 1e6}, {"ha", 1e4}, {"acre", 4046.8564224}, {"ft2", .09290304},
                                {"pyeong", 400.0 / 121.0}};
static const unit_t U_VOL[] = {{"L", 1}, {"mL", .001}, {"m3", 1000}, {"gal US", 3.785411784}, {"qt US", .946352946},
                               {"cup US", .2365882365}, {"fl oz US", .0295735295625}};
static const unit_t U_SPEED[] = {{"m/s", 1}, {"km/h", 1 / 3.6}, {"mph", .44704}, {"knot", 1852.0 / 3600}, {"ft/s", .3048}};
static const unit_t U_DATA[] = {{"bit", .125}, {"B", 1}, {"KB", 1e3}, {"MB", 1e6}, {"GB", 1e9}, {"TB", 1e12},
                                {"KiB", 1024}, {"MiB", 1048576}, {"GiB", 1073741824}};
static const unit_t U_PRES[] = {{"Pa", 1}, {"hPa", 100}, {"kPa", 1000}, {"bar", 1e5}, {"atm", 101325},
                                {"psi", 6894.757293168}, {"mmHg", 133.322387415}};
static const unit_t U_TIME[] = {{"s", 1}, {"ms", .001}, {"min", 60}, {"h", 3600}, {"day", 86400}, {"week", 604800}};
static const struct {
    const char *name;
    const unit_t *u;
    int n;
} UCAT[] = {
    {"Length", U_LEN, 9}, {"Weight", U_MASS, 6}, {"Temperature", U_TEMP, 3}, {"Area", U_AREA, 6}, {"Volume", U_VOL, 7},
    {"Speed", U_SPEED, 5}, {"Data", U_DATA, 9}, {"Pressure", U_PRES, 7}, {"Time", U_TIME, 6},
};
#define NUCAT 9
static const char *const UCAT_NAMES[] = {"Length", "Weight", "Temperature", "Area", "Volume", "Speed", "Data", "Pressure", "Time"};
static const char *s_unit_names[9];

static double to_kelvin(int u, double v)
{
    return u == 0 ? v + 273.15 : u == 1 ? (v - 32) * 5 / 9 + 273.15 : v;
}

static double from_kelvin(int u, double k)
{
    return u == 0 ? k - 273.15 : u == 1 ? (k - 273.15) * 9 / 5 + 32 : k;
}

static void c_units(form_t *fm)
{
    int cat = fm->f[0].pick % NUCAT;
    const unit_t *u = UCAT[cat].u;
    int n = UCAT[cat].n;
    for (int i = 0; i < n; i++) {
        s_unit_names[i] = u[i].name;
    }
    ff_t *from = &fm->f[2], *val = &fm->f[1];
    from->opts = s_unit_names;
    from->nopts = n;
    if (from->pick >= n) {
        from->pick = 0;
    }
    for (int i = 0; i < 9; i++) {
        ff_t *o = &fm->f[3 + i];
        o->hide = i >= n || i == from->pick;
        if (o->hide) {
            continue;
        }
        o->label = u[i].name;
        if (!val->has) {
            set_out(o, "-", C_DIM);
            continue;
        }
        double r = cat == 2 ? from_kelvin(i, to_kelvin(from->pick, val->v)) : val->v * u[from->pick].f / u[i].f;
        char b[28];
        if (fabs(r) >= 1e-4 && fabs(r) < 1e12) {
            snprintf(b, sizeof(b), "%.10g", r);
        } else {
            snprintf(b, sizeof(b), "%.6g", r);
        }
        set_out(o, b, 0);
    }
    val->unit = u[from->pick].name;
    if (!val->has) {
        note(fm, C_DIM, " Type a value");
    }
}

/* ---------- everyday ---------- */

static const char *const PCT_MODES[] = {"X% of Y", "X is ?% of Y", "change X->Y", "X with Y% off", "X plus Y%"};

static void c_percent(form_t *fm)
{
    ff_t *m = &fm->f[0], *x = &fm->f[1], *y = &fm->f[2];
    static const char *const XL[] = {"Percent X", "Part X", "From X", "Price X", "Amount X"};
    static const char *const YL[] = {"Of Y", "Whole Y", "To Y", "Off Y %", "Plus Y %"};
    x->label = XL[m->pick];
    y->label = YL[m->pick];
    x->unit = m->pick == 0 ? "%" : "";
    y->unit = m->pick >= 3 ? "%" : "";
    if (!x->has || !y->has) {
        note(fm, C_DIM, " Type X and Y");
        return;
    }
    char b[28], s[24];
    double X = x->v, Y = y->v, r = 0, r2 = NAN;
    const char *l1 = "Result", *l2 = "";
    switch (m->pick) {
    case 0: r = X / 100 * Y; break;
    case 1: r = Y ? X / Y * 100 : NAN; break;
    case 2: r = X ? (Y - X) / fabs(X) * 100 : NAN; r2 = Y - X; l2 = "Difference"; break;
    case 3: r = X * (1 - Y / 100); r2 = X * Y / 100; l1 = "Price"; l2 = "You save"; break;
    default: r = X * (1 + Y / 100); r2 = X * Y / 100; l1 = "Total"; l2 = "Added"; break;
    }
    if (!isfinite(r)) {
        note(fm, C_ERR, " Can't divide by zero");
        return;
    }
    if (m->pick == 1 || m->pick == 2) {
        snprintf(b, sizeof(b), m->pick == 2 ? "%+.4g %%" : "%.4g %%", r);
    } else {
        calc_fmt_money(r, s, sizeof(s));
        strlcpy(b, s, sizeof(b));
    }
    fm->f[3].label = l1;
    set_out(&fm->f[3], b, 0);
    fm->f[4].hide = isnan(r2);
    if (!isnan(r2)) {
        calc_fmt_money(r2, s, sizeof(s));
        fm->f[4].label = l2;
        set_out(&fm->f[4], s, 0);
    }
}

static const char *const ROUND_TO[] = {"no rounding", "up to 10", "up to 100", "up to 1000"};

static void c_split(form_t *fm)
{
    ff_t *tot = &fm->f[0], *ppl = &fm->f[1], *tip = &fm->f[2], *rnd = &fm->f[3];
    if (!tot->has || !ppl->has || ppl->v < 1) {
        note(fm, C_DIM, " The total and how many people");
        return;
    }
    double t = tot->v * (1 + (tip->has ? tip->v : 0) / 100);
    int n = (int)ppl->v;
    double each = t / n;
    static const double R[] = {0, 10, 100, 1000};
    double r = R[rnd->pick % 4];
    double each_r = r ? ceil(each / r) * r : each;
    char s[24];
    calc_fmt_money(t - tot->v, s, sizeof(s));
    set_out(&fm->f[4], s, 0);
    calc_fmt_money(t, s, sizeof(s));
    set_out(&fm->f[5], s, 0);
    calc_fmt_money(each_r, s, sizeof(s));
    set_out(&fm->f[6], s, 0);
    fm->f[7].hide = !r;
    if (r) {
        calc_fmt_money(each_r * n - t, s, sizeof(s));
        set_out(&fm->f[7], s, 0);
    }
}

static const char *const TAX_MODES[] = {"before tax", "tax included"};

static void c_tax(form_t *fm)
{
    ff_t *amt = &fm->f[0], *rate = &fm->f[1], *mode = &fm->f[2];
    if (!amt->has || !rate->has) {
        note(fm, C_DIM, " The amount and the tax rate");
        return;
    }
    double r = rate->v / 100, net = mode->pick ? amt->v / (1 + r) : amt->v;
    char s[24];
    calc_fmt_money(net, s, sizeof(s));
    set_out(&fm->f[3], s, 0);
    calc_fmt_money(net * r, s, sizeof(s));
    set_out(&fm->f[4], s, 0);
    calc_fmt_money(net * (1 + r), s, sizeof(s));
    set_out(&fm->f[5], s, 0);
}

/* days since 1970-01-01 (proleptic Gregorian) and back: H. Hinnant's algorithms */
static long days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
    z += 719468;
    long era = (z >= 0 ? z : z - 146096) / 146097;
    long doe = z - era * 146097;
    long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = yoe + era * 400 + (*m <= 2);
}

static const char *const WDAY[] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};   /* day 0 = 1970-01-01, a Thursday */

static const char *wday(long z)
{
    return WDAY[((z % 7) + 7) % 7];
}

static bool today(long *z)
{
    time_t t = time(NULL);
    if (t < 1700000000) {                 /* not set yet: no network time */
        return false;
    }
    struct tm tm;
    localtime_r(&t, &tm);
    *z = days_from_civil(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    return true;
}

/* "2026-12-25", "2026.12.25", "20261225", "12-25" (this year); empty = today */
static bool parse_date(const char *s, long *z)
{
    int y, m, d;
    long t;
    bool have_today = today(&t);
    if (!*s) {
        if (!have_today) {
            return false;
        }
        *z = t;
        return true;
    }
    if (sscanf(s, "%d%*[-./]%d%*[-./]%d", &y, &m, &d) == 3) {
        /* y-m-d */
    } else if (strlen(s) == 8 && sscanf(s, "%4d%2d%2d", &y, &m, &d) == 3) {
        /* yyyymmdd */
    } else if (sscanf(s, "%d%*[-./]%d", &m, &d) == 2 && have_today) {
        int ty, tm_, td;
        civil_from_days(t, &ty, &tm_, &td);
        y = ty;
    } else {
        return false;
    }
    if (m < 1 || m > 12 || d < 1 || d > 31 || y < 1 || y > 9999) {
        return false;
    }
    *z = days_from_civil(y, m, d);
    int y2, m2, d2;
    civil_from_days(*z, &y2, &m2, &d2);
    return m2 == m && d2 == d;            /* 2-30 is not a date */
}

static void date_str(long z, char *out, size_t n)
{
    int y, m, d;
    civil_from_days(z, &y, &m, &d);
    snprintf(out, n, "%04d-%02d-%02d %s", y, m, d, wday(z));
}

static void c_date(form_t *fm)
{
    ff_t *a = &fm->f[1], *b = &fm->f[2], *nd = &fm->f[3];
    long t, za, zb;
    char s[28];
    bool ht = today(&t);
    if (ht) {
        date_str(t, s, sizeof(s));
        set_out(&fm->f[0], s, C_FG);
    } else {
        set_out(&fm->f[0], "unknown", C_DIM);
    }
    bool ha = parse_date(a->text, &za), hb = b->text[0] && parse_date(b->text, &zb);
    if (a->text[0] && !ha) {
        note(fm, C_ERR, " Dates: 2026-12-25 or 12-25");
        return;
    }
    if (b->text[0] && !hb) {
        note(fm, C_ERR, " Dates: 2026-12-25 or 12-25");
        return;
    }
    if (!ha) {
        note(fm, C_WARN, " Today unknown: join Wi-Fi once");
        return;
    }
    if (hb) {
        long diff = zb - za;
        snprintf(s, sizeof(s), "%ld days", diff);
        set_out(&fm->f[4], s, 0);
        snprintf(s, sizeof(s), "%.1f weeks", diff / 7.0);
        set_out(&fm->f[5], s, 0);
        if (ht) {
            long dd = zb - t;
            snprintf(s, sizeof(s), dd == 0 ? "D-Day" : dd > 0 ? "D-%ld" : "D+%ld", dd > 0 ? dd : -dd);
            set_out(&fm->f[6], s, 0);
        }
    } else {
        set_out(&fm->f[4], "-", C_DIM);
        set_out(&fm->f[5], "-", C_DIM);
        set_out(&fm->f[6], "-", C_DIM);
    }
    if (nd->has) {
        date_str(za + (long)floor(nd->v), s, sizeof(s));
        set_out(&fm->f[7], s, 0);
    } else {
        set_out(&fm->f[7], "-", C_DIM);
    }
    note(fm, C_DIM, a->text[0] ? " 2026-12-25, 12-25 or 20261225" : " Date A empty: today");
}

/* ---------- the forms ---------- */

#define NUM(l, u) {.type = F_NUM, .label = l, .unit = u}
#define NUMD(l, u, d) {.type = F_NUM, .label = l, .unit = u, .has = true, .v = d}
#define OUT(l) {.type = F_OUT, .label = l}
#define PICK(l, o) {.type = F_PICK, .label = l, .opts = o, .nopts = sizeof(o) / sizeof(o[0])}
#define TEXT(l) {.type = F_TEXT, .label = l}

static void run_form(const char *id, const char *ttl, const ff_t *tmpl, int n, int fmt, void (*compute)(form_t *),
                     void (*extra)(form_t *))
{
    ff_t *f = malloc(n * sizeof(ff_t));
    if (!f) {
        return;
    }
    memcpy(f, tmpl, n * sizeof(ff_t));
    form_t fm = {.id = id, .title = ttl, .f = f, .n = n, .fmt = fmt, .compute = compute, .extra = extra};
    form_run(&fm);
    free(f);
}

static void electronics_screen(void)
{
    static int sel;
    while (1) {
        const char *items[] = {"Ohm's law", "LED resistor", "Voltage divider", "Resistor colours", "RC filter / timing",
                               "Battery life"};
        int pick = list_menu("Electronics", items, 6, &sel, " Enter: open  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            static const ff_t t[] = {NUM("Voltage V", "V"), NUM("Current I", "A"), NUM("Resistance R", "ohm"), NUM("Power P", "W")};
            run_form("ohm", "Ohm's law", t, 4, FMT_SI, c_ohm, NULL);
        } else if (pick == 1) {
            static const ff_t t[] = {NUMD("Supply", "V", 5), NUMD("LED Vf", "V", 2), NUMD("LED current", "A", 0.01),
                                     OUT("Resistor"), OUT("E12 (up)"), OUT("E24 (up)"), OUT("Current then"), OUT("Power in R")};
            run_form("led", "LED resistor", t, 8, FMT_SI, c_led, NULL);
        } else if (pick == 2) {
            static const ff_t t[] = {NUM("Vin", "V"), NUM("R1 (top)", "ohm"), NUM("R2 (bottom)", "ohm"), NUM("Vout", "V"),
                                     OUT("Current"), OUT("Standard value")};
            run_form("div", "Voltage divider", t, 6, FMT_SI, c_divider, NULL);
        } else if (pick == 3) {
            ff_t t[] = {PICK("Bands", BANDS), PICK("Band 1", COLORS), PICK("Band 2", COLORS), PICK("Band 3", COLORS),
                        PICK("Multiplier", MULTS), PICK("Tolerance", TOLS), NUM("Value", "ohm")};
            t[1].pick = 1;
            t[4].pick = 4;                   /* brown black red: 1k */
            t[5].pick = 5;
            run_form("col", "Resistor colours", t, 7, FMT_SI, c_colors, x_colors);
        } else if (pick == 4) {
            static const ff_t t[] = {NUM("R", "ohm"), NUM("C", "F"), NUM("Cutoff f", "Hz"), OUT("Time const."), OUT("To 99% (5RC)")};
            run_form("rc", "RC filter / timing", t, 5, FMT_SI, c_rc, NULL);
        } else {
            static const ff_t t[] = {NUM("Capacity", "mAh"), NUM("Avg current", "mA"), NUMD("Efficiency", "%", 85),
                                     OUT("Runs for"), OUT("That is")};
            run_form("bat", "Battery life", t, 5, FMT_PLAIN, c_battery, NULL);
        }
    }
}

static void units_screen(void)
{
    ff_t t[12] = {PICK("Category", UCAT_NAMES), NUM("Value", ""), {.type = F_PICK, .label = "From"}};
    for (int i = 0; i < 9; i++) {
        t[3 + i] = (ff_t)OUT("");
    }
    run_form("unit", "Units", t, 12, FMT_PLAIN, c_units, NULL);
}

static void everyday_screen(void)
{
    static int sel;
    while (1) {
        const char *items[] = {"Percent", "Split a bill", "Tax", "Dates / D-day"};
        int pick = list_menu("Everyday", items, 4, &sel, " Enter: open  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            static const ff_t t[] = {PICK("Mode", PCT_MODES), NUM("X", ""), NUM("Y", ""), OUT("Result"), OUT("")};
            run_form("pct", "Percent", t, 5, FMT_MONEY, c_percent, NULL);
        } else if (pick == 1) {
            static const ff_t t[] = {NUM("Total", ""), NUMD("People", "", 2), NUMD("Tip", "%", 0), PICK("Round", ROUND_TO),
                                     OUT("Tip"), OUT("Total + tip"), OUT("Each pays"), OUT("Left over")};
            run_form("split", "Split a bill", t, 8, FMT_MONEY, c_split, NULL);
        } else if (pick == 2) {
            static const ff_t t[] = {NUM("Amount", ""), NUMD("Tax rate", "%", 10), PICK("Amount is", TAX_MODES),
                                     OUT("Before tax"), OUT("Tax"), OUT("With tax")};
            run_form("tax", "Tax", t, 6, FMT_MONEY, c_tax, NULL);
        } else {
            static const ff_t t[] = {OUT("Today"), TEXT("Date A"), TEXT("Date B"), NUM("Days to add", ""),
                                     OUT("A to B"), OUT("In weeks"), OUT("B from today"), OUT("A + days")};
            run_form("date", "Dates", t, 8, FMT_PLAIN, c_date, NULL);
        }
    }
}

/* ================= Graph ================= */

#define G_Y0 PF_UI_ROW_H
#define G_H (PF_UI_ROW_H * 9)
typedef struct {
    int16_t py[PF_UI_W];                  /* screen y of the curve, INT16_MIN: none */
    double x0, x1, y0, y1;
    double gx, gy;                        /* grid steps */
} graph_t;

static double nice_step(double range)
{
    double r = range / 6, p = pow(10, floor(log10(r))), m = r / p;
    return (m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10) * p;
}

static int g_sy(const graph_t *g, double y)
{
    double t = (y - g->y0) / (g->y1 - g->y0);
    double s = G_Y0 + G_H - 1 - t * (G_H - 1);
    return s < -10000 ? -10000 : s > 10000 ? 10000 : (int)lround(s);
}

static int g_sx(const graph_t *g, double x)
{
    double s = (x - g->x0) / (g->x1 - g->x0) * (PF_UI_W - 1);
    return s < -10000 ? -10000 : s > 10000 ? 10000 : (int)lround(s);
}

static void graph_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const graph_t *g = ctx;
    int ax = g_sx(g, 0), ay = g_sy(g, 0);
    uint16_t bg = pf_ui_px(C_BG), grid = pf_ui_px(PF_RGB(34, 38, 52)), axis = pf_ui_px(C_DIM), cur = pf_ui_px(C_ACCENT);
    /* grid columns / rows */
    static uint8_t gcol[PF_UI_W];
    memset(gcol, 0, sizeof(gcol));
    for (double x = ceil(g->x0 / g->gx) * g->gx; x <= g->x1; x += g->gx) {
        int sx = g_sx(g, x);
        if (sx >= 0 && sx < PF_UI_W) {
            gcol[sx] = 1;
        }
    }
    for (int yy = 0; yy < lines; yy++) {
        int sy = y0 + yy;
        uint16_t *row = buf + yy * PF_UI_W;
        double wy = g->y0 + (G_Y0 + G_H - 1 - sy) * (g->y1 - g->y0) / (G_H - 1);
        double k = wy / g->gy;
        bool grow = fabs(k - round(k)) * g->gy < (g->y1 - g->y0) / (G_H - 1) / 2;
        for (int x = 0; x < PF_UI_W; x++) {
            uint16_t c = (grow || gcol[x]) ? grid : bg;
            if (x == ax || sy == ay) {
                c = axis;
            }
            int a = g->py[x], b = x ? g->py[x - 1] : a;
            if (a != INT16_MIN) {
                if (b == INT16_MIN || abs(a - b) > G_H * 2) {
                    b = a;               /* a jump (tan): no line across */
                }
                int lo = a < b ? a : b, hi = a < b ? b : a;
                if (sy >= lo && sy <= hi) {
                    c = cur;
                }
            }
            row[x] = c;
        }
    }
}

static void graph_plot(graph_t *g, calc_ctx_t *c, const char *expr, bool fit)
{
    calc_result_t r;
    double v[PF_UI_W];
    bool ok[PF_UI_W];
    c->has_x = true;
    double lo = INFINITY, hi = -INFINITY;
    for (int x = 0; x < PF_UI_W; x++) {
        c->x = g->x0 + (g->x1 - g->x0) * x / (PF_UI_W - 1);
        ok[x] = calc_peek(c, expr, &r);
        v[x] = r.v;
        if (ok[x]) {
            lo = fmin(lo, v[x]);
            hi = fmax(hi, v[x]);
        }
    }
    c->has_x = false;
    if (fit && lo <= hi) {
        if (hi - lo < 1e-9) {
            lo -= 1;
            hi += 1;
        }
        double pad = (hi - lo) * 0.08;
        g->y0 = lo - pad;
        g->y1 = hi + pad;
        if (g->y1 - g->y0 > 1e6) {         /* tan: keep it sane */
            g->y0 = -10;
            g->y1 = 10;
        }
    }
    for (int x = 0; x < PF_UI_W; x++) {
        int sy = ok[x] ? g_sy(g, v[x]) : 0;
        g->py[x] = ok[x] && sy > -5000 && sy < 5000 ? sy : INT16_MIN;
    }
    g->gx = nice_step(g->x1 - g->x0);
    g->gy = nice_step(g->y1 - g->y0);
}

static void graph_screen(void)
{
    graph_t *g = calloc(1, sizeof(graph_t));
    if (!g) {
        return;
    }
    calc_ctx_t c;
    cx_load();
    c = s_cx;
    ed_t e;
    ed_set(&e, st_get("graph.expr", "sin(x)*x"));
    g->x0 = st_getd("graph.x0", -10);
    g->x1 = st_getd("graph.x1", 10);
    g->y0 = st_getd("graph.y0", -10);
    g->y1 = st_getd("graph.y1", 10);
    bool editing = false, fit = !st_get("graph.y0", NULL), plot = true;
    c.deg = false;                       /* x is radians on a graph */
    char err[PF_UI_COLS + 1] = "";
    pf_kbd_flush();
    while (1) {
        if (plot) {
            calc_result_t r;
            c.has_x = true;
            c.x = (g->x0 + g->x1) / 2;
            bool okx = calc_peek(&c, e.b, &r);
            c.has_x = false;
            err[0] = 0;
            if (!okx && r.err && strcmp(r.err, "not a number") && strcmp(r.err, "too big") && strcmp(r.err, "division by zero")) {
                snprintf(err, sizeof(err), " %.28s", r.err);
            }
            graph_plot(g, &c, e.b, fit);
            fit = false;
            plot = false;
            char t[PF_UI_COLS + 1];
            snprintf(t, sizeof(t), "y = %.24s", e.b);
            title(t);
            pf_ui_render(G_Y0, G_H, graph_cb, g);
            char a[16], b[16], lab[PF_UI_COLS + 1];
            calc_fmt_si(g->y1, a, sizeof(a));
            pf_ui_text(2, G_Y0 + 1, 1, C_DIM, C_BG, a);
            calc_fmt_si(g->y0, a, sizeof(a));
            pf_ui_text(2, G_Y0 + G_H - 12, 1, C_DIM, C_BG, a);
            calc_fmt_si(g->x0, a, sizeof(a));
            calc_fmt_si(g->x1, b, sizeof(b));
            snprintf(lab, sizeof(lab), "x %s .. %s", a, b);
            pf_ui_line(ROW_HINT, C_DIM, C_BG, "");
            if (!editing) {
                text_right(ROW_HINT, C_DIM, C_BG, lab);
                pf_ui_text(0, row_y(ROW_HINT), 1, C_DIM, C_BG, "Enter:edit +-:zoom a:fit");
            }
            if (err[0]) {
                pf_ui_line(ROW_HINT, C_ERR, C_BG, err);
            }
        }
        if (editing) {
            pf_ui_fill(0, row_y(ROW_HINT), PF_UI_W, PF_UI_ROW_H, C_FIELD);
            pf_ui_text(0, row_y(ROW_HINT), 1, C_ACCENT, C_FIELD, "y=");
            ed_draw(&e, 16, row_y(ROW_HINT), PF_UI_COLS - 2, C_FG, C_FIELD);
        }
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(1000))) {
            continue;
        }
        if (editing) {
            if (k.key == PF_KEY_ENTER || k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
                editing = false;
                fit = k.key == PF_KEY_ENTER;
                plot = true;
            } else {
                ed_key(&e, &k);
            }
            continue;
        }
        double w = g->x1 - g->x0, h = g->y1 - g->y0;
        if (k.key == PF_KEY_G0 || k.key == PF_KEY_ESC || k.key == '`') {
            break;
        } else if (k.key == PF_KEY_ENTER || k.key == PF_KEY_TAB) {
            editing = true;
            plot = true;
        } else if (k_left(&k)) {
            g->x0 -= w / 5;
            g->x1 -= w / 5;
            plot = true;
        } else if (k_right(&k)) {
            g->x0 += w / 5;
            g->x1 += w / 5;
            plot = true;
        } else if (k_up(&k)) {
            g->y0 += h / 5;
            g->y1 += h / 5;
            plot = true;
        } else if (k_down(&k)) {
            g->y0 -= h / 5;
            g->y1 -= h / 5;
            plot = true;
        } else if (k.key == '=' || k.key == '+' || k.key == '-' || k.key == '_') {
            double s = (k.key == '=' || k.key == '+') ? 0.5 : 2;
            double cx = (g->x0 + g->x1) / 2, cy = (g->y0 + g->y1) / 2;
            g->x0 = cx - w * s / 2;
            g->x1 = cx + w * s / 2;
            g->y0 = cy - h * s / 2;
            g->y1 = cy + h * s / 2;
            plot = true;
        } else if (k.key == 'a') {
            fit = plot = true;
        } else if (k.key == '0') {
            g->x0 = -10;
            g->x1 = 10;
            fit = plot = true;
        }
    }
    st_set("graph.expr", e.b);
    st_setd("graph.x0", g->x0);
    st_setd("graph.x1", g->x1);
    st_setd("graph.y0", g->y0);
    st_setd("graph.y1", g->y1);
    st_save();
    free(g);
}

/* ================= home ================= */

void calc_screen_home(void)
{
    st_load();
    static int sel = -1;
    if (sel < 0) {
        sel = atoi(st_get("last", "0"));
    }
    static const tools_tile_t tiles[] = {
        {icon_calc, "Calc", "Type a sum: 2*(3+4)^2, sqrt(2), 4.7k"},
        {icon_c_prog, "Programmer", "Hex, binary, bits, 8-64 bit"},
        {icon_c_elec, "Electronics", "Ohm, LED resistor, colours, RC"},
        {icon_c_units, "Units", "Length, weight, temperature..."},
        {icon_c_life, "Everyday", "Percent, split a bill, tax, dates"},
        {icon_c_graph, "Graph", "y = f(x) on the screen"},
    };
    while (1) {
        int pick = tools_tiles("Calculator", tiles, 6, &sel);
        if (pick < 0) {
            break;
        }
        char b[4];
        snprintf(b, sizeof(b), "%d", pick);
        st_set("last", b);
        switch (pick) {
        case 0: calc_screen(); break;
        case 1: prog_screen(); break;
        case 2: electronics_screen(); break;
        case 3: units_screen(); break;
        case 4: everyday_screen(); break;
        default: graph_screen(); break;
        }
    }
    st_save();
    free(s_st);
    s_st = NULL;
    s_nst = 0;
}
