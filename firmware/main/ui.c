/*
 * On-device menu. The main task owns the LCD; everything here runs in it.
 *
 * Home: animated icon carousel (home_screen). Other screens use text rows of
 * the anti-aliased 8x12 font (30 x 11 cells):
 *   row 0      title bar
 *   rows 1-8   content (8 lines)
 *   row 9      status line
 *   row 10     key hints
 *
 * Keys: up = ; (or fn+;)  down = . (or fn+.)  select = Enter
 *       back / stop = Esc (fn+`), ` , Backspace or the G0 button
 *       text fields: type normally; Esc (fn+`) or G0 cancels, Tab shows/hides
 */
#include <dirent.h>
#include <math.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "pf_kbd.h"
#include "pf_log.h"
#include "pf_net.h"
#include "pf_usb.h"
#include "pf_update.h"
#include "pf_board.h"
#include "pf_runner.h"
#include "pf_appapi.h"
#include "pf_ui.h"
#include "nvs.h"
#include <stdarg.h>
#include "esp_log.h"
#include "icons.h"
#include "app_cfg.h"
#include "ui_priv.h"
#include "ui_tools.h"

static const char *TAG = "ui";

static const ui_ctx_t *s_ctx;
const ui_ctx_t *ui_ctx(void) { return s_ctx; }

/* ---------- small helpers ---------- */

static size_t heap_kb(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
}

/* ---- status icons on the right of the title bar: USB, Wi-Fi bars, battery ---- */

#define ICONS_X 150          /* title text stops before this (18 cols) */
#define VOL_SHOW_US 1500000  /* volume / brightness after Fn / Opt+[ ]: shown this long in place of the icons */
static uint16_t s_icons_bg = C_BAR;
static int64_t s_icons_next;
static int64_t s_icons_called;   /* the screen keeps the icons up to date (it calls us) */
static char s_icons_key[48];
static int s_pop_kind;           /* PF_NOTICE_VOLUME / _BRIGHTNESS shown in the title bar, from s_pop_us */
static int64_t s_pop_us;

/* little speaker, 6x8 at (x, 2); muted: a red x after it */
static void speaker_icon(int x, uint16_t c, bool muted)
{
    pf_ui_fill(x, 4, 2, 4, c);
    pf_ui_fill(x + 2, 3, 1, 6, c);
    pf_ui_fill(x + 3, 2, 1, 8, c);
    if (muted) {
        const uint16_t red = PF_RGB(255, 95, 85);
        for (int i = 0; i < 4; i++) {
            pf_ui_fill(x + 5 + i, 4 + i, 1, 1, red);
            pf_ui_fill(x + 8 - i, 4 + i, 1, 1, red);
        }
    }
}

/* little sun, 9x9 at (x, 1) */
static void sun_icon(int x, uint16_t c)
{
    pf_ui_fill(x + 3, 3, 3, 5, c);
    pf_ui_fill(x + 2, 4, 5, 3, c);
    pf_ui_fill(x + 4, 1, 1, 1, c);
    pf_ui_fill(x + 4, 9, 1, 1, c);
    pf_ui_fill(x, 5, 1, 1, c);
    pf_ui_fill(x + 8, 5, 1, 1, c);
    pf_ui_fill(x + 1, 2, 1, 1, c);
    pf_ui_fill(x + 7, 2, 1, 1, c);
    pf_ui_fill(x + 1, 8, 1, 1, c);
    pf_ui_fill(x + 7, 8, 1, 1, c);
}

/* Fn / Opt+[ ] changed the volume or brightness: icon, ten steps and the level, for a moment */
static void draw_level(void)
{
    bool bright = s_pop_kind == PF_NOTICE_BRIGHTNESS;
    pf_power_cfg_t pc;
    pf_power_get(&pc);
    int v = bright ? pc.bright : pf_volume_get();
    const uint16_t bg = s_icons_bg;
    pf_ui_fill(ICONS_X, 0, PF_UI_W - ICONS_X, PF_UI_ROW_H, bg);
    int x = ICONS_X;
    if (bright) {
        sun_icon(x, PF_WHITE);
        x += 12;
    } else {
        speaker_icon(x, PF_WHITE, v == 0);
        x += v == 0 ? 12 : 8;
    }
    for (int i = 0; i < 10; i++) {
        pf_ui_fill(x + i * 4, 3, 3, 6, i < v / 10 ? PF_ORANGE : PF_RGB(60, 64, 78));
    }
    char s[8];
    snprintf(s, sizeof(s), v || bright ? "%d%%" : "Mute", v);
    pf_ui_text_aa(PF_UI_W - 5 - (int)strlen(s) * pf_font_s.w, 0, &pf_font_s, PF_WHITE, bg, s);
}

void draw_sys_icons(bool force)
{
    int64_t now = esp_timer_get_time();
    s_icons_called = now;
    if (!force && now < s_icons_next) {
        return;
    }
    s_icons_next = now + 2000000;
    if (s_pop_kind && now - s_pop_us < VOL_SHOW_US) {
        s_icons_next = s_pop_us + VOL_SHOW_US;   /* back to the icons right after */
        pf_power_cfg_t pc;
        pf_power_get(&pc);
        char vk[24];
        snprintf(vk, sizeof(vk), "p%d%d%d%x", s_pop_kind, pf_volume_get(), pc.bright, s_icons_bg);
        if (force || strcmp(vk, s_icons_key) != 0) {
            strcpy(s_icons_key, vk);
            draw_level();
        }
        return;
    }
    static int anim;
    pf_battery_t b;
    pf_board_battery(&b);
    pf_net_status_t net;
    pf_net_get_status(&net);
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    /* Wi-Fi icon state: 0 none (radio off), 1 not connected, 2 connecting, 3 connected, 4 hotspot */
    int wst = net.mode == PF_NET_MODE_OFF ? 0 : net.ap_on ? 4 : net.state == PF_NET_CONNECTED ? 3
            : net.state == PF_NET_CONNECTING ? 2 : 1;
    int bars = 0;
    if (wst == 3) {
        bars = net.rssi >= -55 ? 4 : net.rssi >= -65 ? 3 : net.rssi >= -75 ? 2 : 1;
    } else if (wst == 2) {
        anim = (anim + 1) % 4;             /* bars fill up one by one while joining */
        bars = anim + 1;
        s_icons_next = now + 400000;
    }
    char key[40];
    bool muted = pf_volume_get() == 0;
    snprintf(key, sizeof(key), "%d%d%d%d%d%d%d%d%x", b.present, b.pct, b.charging, b.usb, bars,
             wst, usb.link_up, muted, s_icons_bg);
    if (!force && strcmp(key, s_icons_key) == 0) {
        return;
    }
    strcpy(s_icons_key, key);

    const uint16_t bg = s_icons_bg, dim = PF_RGB(90, 96, 110);
    pf_ui_fill(ICONS_X, 0, PF_UI_W - ICONS_X, PF_UI_ROW_H, bg);
    int x = PF_UI_W - 5;                   /* keep clear of the bezel */

    /* battery: 15x8 body + 2x4 nub */
    x -= 2;
    uint16_t fillc = !b.present ? dim : b.charging ? PF_RGB(80, 200, 255)
                   : b.pct <= 15 ? PF_RGB(255, 70, 60) : b.pct <= 35 ? PF_RGB(255, 200, 40) : PF_RGB(110, 220, 110);
    pf_ui_fill(x, 4, 2, 4, PF_GRAY);
    x -= 15;
    pf_ui_fill(x, 2, 15, 1, PF_GRAY);
    pf_ui_fill(x, 9, 15, 1, PF_GRAY);
    pf_ui_fill(x, 2, 1, 8, PF_GRAY);
    pf_ui_fill(x + 14, 2, 1, 8, PF_GRAY);
    int w = b.present ? (b.pct * 11 + 50) / 100 : 0;
    if (w > 0) {
        pf_ui_fill(x + 2, 4, w, 4, fillc);
    }
    if (b.charging) {                      /* little bolt */
        pf_ui_fill(x + 7, 3, 2, 3, PF_WHITE);
        pf_ui_fill(x + 6, 5, 4, 1, PF_WHITE);
        pf_ui_fill(x + 6, 6, 2, 3, PF_WHITE);
    }
    char pct[6];
    if (b.present) {
        snprintf(pct, sizeof(pct), "%d%%", b.pct);
    } else {
        snprintf(pct, sizeof(pct), "USB");
    }
    int tw = (int)strlen(pct) * pf_font_s.w;
    x -= tw + 2;
    pf_ui_text_aa(x, 0, &pf_font_s, b.charging ? PF_RGB(80, 200, 255) : PF_RGB(200, 204, 214), bg, pct);

    /* Wi-Fi: connected = white bars by signal, connecting = amber bars filling up,
     * not connected = dim bars with a red cross, hotspot = "AP", radio off = nothing */
    if (wst == 4) {
        x -= 6 + 16;
        pf_ui_text_aa(x, 0, &pf_font_s, PF_RGB(255, 180, 60), bg, "AP");
    } else if (wst != 0) {
        x -= 6 + 11;
        const uint16_t amber = PF_RGB(255, 180, 60), amber_dim = PF_RGB(90, 70, 30);
        for (int i = 0; i < 4; i++) {
            int h = 2 + i * 2;
            uint16_t c = wst == 3 ? (i < bars ? PF_WHITE : dim) : wst == 2 ? (i < bars ? amber : amber_dim) : PF_RGB(60, 64, 78);
            pf_ui_fill(x + i * 3, 10 - h, 2, h, c);
        }
        if (wst == 1) {                    /* small red x over the bars */
            const uint16_t red = PF_RGB(255, 95, 85);
            for (int i = 0; i < 5; i++) {
                pf_ui_fill(x + 6 + i, 1 + i, 1, 1, red);
                pf_ui_fill(x + 10 - i, 1 + i, 1, 1, red);
            }
        }
    }
    /* USB network link */
    if (usb.link_up) {
        x -= 4 + 3 * pf_font_s.w;
        pf_ui_text_aa(x, 0, &pf_font_s, PF_RGB(120, 200, 255), bg, "USB");
    }
    /* muted: a speaker with a red x */
    if (muted) {
        x -= 5 + 9;
        speaker_icon(x, PF_RGB(200, 204, 214), true);
    }
}

/* pf_kbd: Fn / Opt+[ ] changed the volume or brightness (in this, the UI task) */
static void level_notice(int what)
{
    s_pop_kind = what;
    s_pop_us = esp_timer_get_time();
    if (!pf_appapi_display_owned() && s_pop_us - s_icons_called < 2500000) {
        draw_sys_icons(true);                  /* only where a screen shows the icons */
    }
}

void title(const char *t)
{
    char line[PF_UI_COLS + 1];
    snprintf(line, sizeof(line), " %-.17s", t);
    pf_ui_line(ROW_TITLE, C_ACCENT, C_BAR, line);
    s_icons_bg = C_BAR;
    draw_sys_icons(true);
}

void hint(const char *t)
{
    pf_ui_line(ROW_HINT, C_DIM, C_BG, t);
    pf_ui_fill(0, PF_UI_ROWS * PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROWS * PF_UI_ROW_H, C_BG);
}

void status(uint16_t color, const char *t)
{
    char line[PF_UI_COLS + 1];
    snprintf(line, sizeof(line), " %s", t);          /* same left margin as list rows */
    pf_ui_line(ROW_STATUS, color, C_BG, line);
}

void clear_body(void)
{
    for (int r = 1; r < ROW_HINT; r++) {
        pf_ui_line(r, C_FG, C_BG, "");
    }
}

__attribute__((unused)) static void net_line(char *out, size_t n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    switch (net.state) {
    case PF_NET_CONNECTED:  snprintf(out, n, "wifi %s", net.ip); break;
    case PF_NET_CONNECTING: snprintf(out, n, "wifi joining %.8s", net.ssid); break;
    default:
        if (net.ap_on) {
            snprintf(out, n, "hotspot %s", net.ap_ssid);
        } else if (net.state == PF_NET_IDLE) {
            snprintf(out, n, "wifi not set up");
        } else {
            snprintf(out, n, "wifi searching");
        }
        break;
    }
}


/* Show a message until any key. */
void message(const char *ttl, const char *const lines[], int n, uint16_t color)
{
    title(ttl);
    clear_body();
    for (int i = 0; i < n && i < LIST_ROWS; i++) {
        char line[PF_UI_COLS + 1];
        snprintf(line, sizeof(line), " %s", lines[i]);
        pf_ui_line(ROW_FIRST + i, i == 0 ? color : C_FG, C_BG, line);
    }
    hint(" any key: back");
    pf_kbd_flush();
    pf_key_t k;
    while (!pf_kbd_get(&k, portMAX_DELAY)) {
    }
}

/* ---------- list widget ---------- */


/* One list row; the selected one gets a soft highlight and an orange marker. */
static void list_row_c(int row, const char *text, bool on, uint16_t fg)
{
    pf_ui_line(row, on ? PF_WHITE : fg, on ? C_SEL_BG : C_BG, text);
    if (on) {
        pf_ui_fill(0, row * PF_UI_ROW_H + 1, 3, PF_UI_ROW_H - 2, C_ACCENT);
    }
}

static void list_row(int row, const char *text, bool on)
{
    pf_ui_line(row, on ? PF_WHITE : C_FG, on ? C_SEL_BG : C_BG, text);
    if (on) {
        pf_ui_fill(0, row * PF_UI_ROW_H + 1, 3, PF_UI_ROW_H - 2, C_ACCENT);
    }
}

static bool s_list_dirty;          /* set by a refresh callback: list_menu redraws the rows */

void ui_list_dirty(void) { s_list_dirty = true; }

static list_key_fn s_list_key;     /* one call of list_menu: keys it does not use */
void ui_list_key_hook(list_key_fn fn) { s_list_key = fn; }
static int *s_list_np;             /* one call of list_menu: the item count may grow */
void ui_list_count_ptr(int *n) { s_list_np = n; }
static int s_list_dir = 1;         /* how the last pick row was changed: +1 Enter / right, -1 left */
int ui_list_dir(void) { return s_list_dir; }

/* a "< value >" row (ui_row ROW_PICK) */
static bool is_pick(const char *t)
{
    size_t l = strlen(t);
    return l > 3 && t[l - 1] == '>' && t[l - 2] == ' ' && strstr(t, "< ") != NULL;
}

static int s_list_period_ms;       /* one call of list_menu: refresh period (default 1 s) */
void ui_list_refresh_ms(int ms) { s_list_period_ms = ms; }

/* Section headings and information lines are drawn dim and never selected. */
static bool is_head(const char *const items[], int i) { return items[i][0] == LIST_SEC || items[i][0] == LIST_INFO; }

/* Returns the chosen index, or -1 for back. *sel keeps the cursor. */
int list_menu(const char *ttl, const char *const items[], int n, int *sel,
                     const char *hint_text, status_fn refresh)
{
    int top = 0, drawn_sel = -1, drawn_top = -1;
    list_key_fn key_hook = s_list_key;
    s_list_key = NULL;
    int *np = s_list_np;
    s_list_np = NULL;
    const int period_ms = s_list_period_ms > 0 ? s_list_period_ms : 1000;
    s_list_period_ms = 0;
    const TickType_t key_wait = pdMS_TO_TICKS(period_ms < 250 ? period_ms : 250);
    title(ttl);
    clear_body();
    hint(hint_text);
    int64_t next_refresh = 0;
    while (*sel < n - 1 && is_head(items, *sel)) {
        (*sel)++;
    }
    while (1) {
        if (np) {
            n = *np;
        }
        if (*sel >= n) {
            *sel = n ? n - 1 : 0;
        }
        if (*sel < top) {
            top = *sel;
            while (top > 0 && is_head(items, top - 1)) {   /* keep the heading in view */
                top--;
            }
        } else if (*sel >= top + LIST_ROWS) {
            top = *sel - LIST_ROWS + 1;
        }
        if (*sel != drawn_sel || top != drawn_top) {
            for (int i = 0; i < LIST_ROWS; i++) {
                int idx = top + i;
                char line[PF_UI_COLS + 1] = "";
                if (idx < n && is_head(items, idx)) {
                    snprintf(line, sizeof(line), " %s", items[idx] + 1);
                    pf_ui_line(ROW_FIRST + i, C_DIM, C_BG, line);
                    continue;
                }
                bool dim = idx < n && items[idx][0] == LIST_DIM;
                if (idx < n) {
                    snprintf(line, sizeof(line), " %s", items[idx] + (dim ? 1 : 0));
                }
                list_row_c(ROW_FIRST + i, line, idx == *sel && idx < n, dim ? C_DIM : C_FG);
            }
            drawn_sel = *sel;
            drawn_top = top;
        }
        if (refresh && esp_timer_get_time() >= next_refresh) {
            refresh();
            next_refresh = esp_timer_get_time() + period_ms * 1000LL;
            if (s_list_dirty) {
                s_list_dirty = false;
                drawn_sel = -1;
                continue;
            }
        }
        pf_key_t k;
        if (!pf_kbd_get_any(&k, key_wait)) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {                      /* the WebIDE's Screen view started */
            title(ttl);
            clear_body();
            hint(hint_text);
            draw_sys_icons(true);
            drawn_sel = -1;
            continue;
        }
        if (k_up(&k) && *sel > 0) {
            int p = *sel - 1;
            while (p > 0 && is_head(items, p)) {
                p--;
            }
            if (!is_head(items, p)) {
                *sel = p;
            }
            if (*sel == p && p <= top) {
                drawn_top = -1;                            /* redraw so the heading shows */
            }
        } else if (k_down(&k) && *sel < n - 1) {
            int p = *sel + 1;
            while (p < n - 1 && is_head(items, p)) {
                p++;
            }
            if (!is_head(items, p)) {
                *sel = p;
            }
        } else if (k_enter(&k) && n > 0) {
            s_list_dir = 1;
            return *sel;
        } else if (k_back(&k)) {
            return -1;
        } else if (!key_hook && n > 0 && (k_left(&k) || k_right(&k)) && is_pick(items[*sel])) {
            s_list_dir = k_right(&k) ? 1 : -1;      /* "< value >": the arrows step the value */
            return *sel;
        } else if (n > LIST_ROWS && (k_left(&k) || k_right(&k))) {
            /* page up / down */
            int p = *sel + (k_right(&k) ? LIST_ROWS : -LIST_ROWS);
            p = p < 0 ? 0 : p >= n ? n - 1 : p;
            while (p < n - 1 && is_head(items, p)) {
                p++;
            }
            *sel = p;
            drawn_top = -1;
        } else if (key_hook) {
            int ret;
            int was = *sel;
            if (key_hook(&k, sel, &ret)) {
                return ret;
            }
            if (*sel != was) {
                drawn_sel = -1;
            }
        }
    }
}

/* ---------- button rules ---------- */

void ui_row(char *out, size_t n, int kind, const char *label, const char *value)
{
    const int w = PF_UI_COLS - 2;               /* list rows start with a space */
    char v[PF_UI_COLS + 1];
    if (kind == ROW_PICK) {
        snprintf(v, sizeof(v), "< %s >", value ? value : "");
    } else {
        snprintf(v, sizeof(v), "%s%s>", value && value[0] ? value : "", value && value[0] ? " " : "");
    }
    int vl = (int)strlen(v), ll = (int)strlen(label);
    if (ll + 1 + vl > w) {
        ll = w - 1 - vl;
        if (ll < 4) {
            ll = 4;
        }
    }
    int gap = w - ll - vl;
    if (gap < 1) {
        gap = 1;
    }
    snprintf(out, n, "%.*s%*s%s", ll, label, gap, "", v);
}

typedef struct {
    const ui_btn_t *b;
    int n;
} btn_ctx_t;

static void btn_draw_cb(uint16_t *buf, int y0, int lines, void *vctx)
{
    const btn_ctx_t *c = vctx;
    uint16_t bg = pf_ui_px(C_BG);
    for (int i = 0; i < PF_UI_W * lines; i++) {
        buf[i] = bg;
    }
    for (int k = 0; k < c->n; k++) {
        const ui_btn_t *b = &c->b[k];
        const int r = 6;
        uint16_t face = pf_ui_px(ui_btn_face(b->sel));
        uint16_t edge = pf_ui_px(b->sel ? C_ACCENT : C_TILE_EDGE);
        int ew = b->sel ? 2 : 1;
        for (int yy = 0; yy < lines; yy++) {
            int sy = y0 + yy - b->y;
            if (sy < 0 || sy >= b->h) {
                continue;
            }
            uint16_t *row = buf + yy * PF_UI_W;
            for (int sx = 0; sx < b->w; sx++) {
                int x = b->x + sx;
                if (x < 0 || x >= PF_UI_W) {
                    continue;
                }
                int dx = sx < r ? r - sx : sx > b->w - 1 - r ? sx - (b->w - 1 - r) : 0;
                int dy = sy < r ? r - sy : sy > b->h - 1 - r ? sy - (b->h - 1 - r) : 0;
                int d2 = dx * dx + dy * dy;
                if (d2 > r * r) {
                    continue;
                }
                bool e = sx < ew || sy < ew || sx >= b->w - ew || sy >= b->h - ew || d2 > (r - ew) * (r - ew);
                row[x] = e ? edge : face;
            }
            if (b->icon) {
                int sz = b->isize, l = b->x + (b->icon_dx ? b->icon_dx : b->w / 2) - sz / 2;
                int t = b->y + b->icon_dy - sz / 2;
                int iy = y0 + yy - t;
                if (iy < 0 || iy >= sz) {
                    continue;
                }
                const uint16_t *src = b->icon + (iy * 16 / sz) * 16;
                for (int ix = 0; ix < sz; ix++) {
                    uint16_t px = src[ix * 16 / sz];
                    if (px == ICON_KEY) {
                        continue;
                    }
                    if (!b->sel) {
                        px = pf_ui_blend(px, ui_btn_face(false), 5);   /* a little quieter */
                    }
                    if (l + ix >= 0 && l + ix < PF_UI_W) {
                        row[l + ix] = pf_ui_px(px);
                    }
                }
            }
        }
    }
}

void ui_buttons_render(int y, int h, const ui_btn_t *b, int n)
{
    btn_ctx_t c = {.b = b, .n = n};
    pf_ui_render(y, h, btn_draw_cb, &c);
}

/* ---------- console (app output) ---------- */

#define CON_COLS PF_UI_COLS
static char s_con[LIST_ROWS][CON_COLS + 1];
static int s_con_cur, s_con_col, s_con_esc;

static void con_reset(void)
{
    memset(s_con, 0, sizeof(s_con));
    s_con_cur = s_con_col = s_con_esc = 0;
}

static void con_newline(void)
{
    s_con_cur = (s_con_cur + 1) % LIST_ROWS;
    memset(s_con[s_con_cur], 0, CON_COLS + 1);
    s_con_col = 0;
}

static void con_feed(const char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (s_con_esc) {                     /* skip ANSI colour codes: ESC [ ... letter */
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
                s_con_esc = 0;
            }
            continue;
        }
        if (c == 0x1b) {
            s_con_esc = 1;
        } else if (c == '\n') {
            con_newline();
        } else if (c == '\t') {
            c = ' ';
        }
        if (c >= 0x20 && c <= 0x7E) {
            if (s_con_col >= CON_COLS) {
                con_newline();
            }
            s_con[s_con_cur][s_con_col++] = c;
        }
    }
}

static void con_draw(void)
{
    for (int i = 0; i < LIST_ROWS; i++) {
        int idx = (s_con_cur + 1 + i) % LIST_ROWS;   /* oldest line first */
        pf_ui_line(ROW_FIRST + i, C_OK, C_BG, s_con[idx]);
    }
}

/* While an app runs: Esc stops it (when the app isn't reading keys itself), and so does
 * G0 held for a second - a short G0 press is the app's (tutorials read the button). */
static bool ui_app_stop_key(const pf_key_t *k)
{
    /* G0 or the Esc key (with or without Fn) stops any app, whatever it reads */
    return k->key == PF_KEY_G0 || k->key == PF_KEY_ESC || k->key == '`';
}

void run_app(const char *app)
{
    char ttl[PF_UI_COLS];
    snprintf(ttl, sizeof(ttl), "Run: %.22s", app);

again:
    title(ttl);
    clear_body();
    con_reset();
    uint32_t since = pf_log_end();
    uint32_t id;
    esp_err_t err = pf_runner_submit(app, NULL, &id);
    if (err != ESP_OK) {
        const char *l[] = {"cannot start app", err == ESP_ERR_INVALID_STATE ? "another app is running"
                           : err == ESP_ERR_NO_MEM ? "not enough memory" : "bad app name"};
        message(ttl, l, 2, C_ERR);
        return;
    }
    hint(" Esc / G0: stop");
    status(C_WARN, "running...");
    pf_kbd_flush();

    bool running = true, drew = false;
    int64_t stop_deadline = 0;
    while (1) {
        char buf[256];
        uint32_t next;
        size_t n;
        bool dirty = false;
        while ((n = pf_log_read(since, buf, sizeof(buf), &next)) > 0) {
            con_feed(buf, n);
            since = next;
            dirty = true;
        }
        /* an app that draws owns the screen; the log comes back when it ends */
        bool app_draws = running && pf_appapi_display_owned();
        if (app_draws) {
            drew = true;
        } else if (dirty) {
            con_draw();
        }

        pf_runner_status_t st;
        pf_runner_get_status(&st);
        if (running && st.done_id >= id) {
            running = false;
            if (drew) {
                title(ttl);
                clear_body();
                con_draw();
            }
            const pf_run_result_t *r = &st.last;
            char line[PF_UI_COLS + 1];
            if (r->err == 0) {
                snprintf(line, sizeof(line), "rc=%d %lldms used %uK", r->exit_code,
                         (long long)(r->run_us / 1000), (unsigned)((r->heap_before - r->heap_loaded) / 1024));
                status(r->exit_code == 0 ? C_OK : C_WARN, line);
            } else {
                snprintf(line, sizeof(line), "%.30s", r->error);
                status(C_ERR, line);
            }
            hint(" Enter: run again  Esc: back");
        }
        if (running && stop_deadline && esp_timer_get_time() > stop_deadline) {
            status(C_ERR, "app won't stop: restarting");
            pf_crumb_set("stop:timeout");
            vTaskDelay(pdMS_TO_TICKS(800));
            esp_restart();
        }

        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(40))) {
            continue;
        }
        if (running ? ui_app_stop_key(&k) : k_back(&k)) {
            if (!running) {
                return;
            }
            if (!stop_deadline) {
                pf_runner_request_stop();
                stop_deadline = esp_timer_get_time() + 3000000;
                status(C_WARN, "stopping...");
            }
        } else if (!running && k_enter(&k)) {
            goto again;
        }
    }
}

/* ---------- screens ---------- */


#define MAX_APPS 40

/*
 * ---------- Apps: one icon grid in two sections ----------
 * System   the built-in apps (Calculator, Files, Keyboard Mode, Lab, Remote...), A-Z
 * My apps  installed in CardputerIDE/apps, newest first (the WebIDE writes "installed"
 *          into <id>.json; else the file's time)
 * Either section can be rearranged (Tab > Move), and any app pinned to the home screen
 * (Tab > Pin). The layout is kept on the SD card, in CardputerIDE/config/apps.txt:
 *     system = <id>,<id>,...   mine = <id>,...   pins = <S|U><id>,... (home order)
 */

typedef void (*sys_fn_t)(void);
typedef struct {
    const char *id;
    const char *title;
    const uint16_t *icon;     /* 16x16 */
    const char *about;
    sys_fn_t run;
} sys_app_t;

static void lab_screen(void) { tools_screen(); }

static const sys_app_t SYS_APPS[] = {
    {"calc", "Calculator", icon_calc, "Calc, programmer, electronics...", calc_screen_home},
    {"clock", "Clock", icon_clock, "Clock, stopwatch, timer, world", clock_screen},
    {"files", "Files", icon_files, "SD card files, USB drive", files_screen},
    {"keyboard", "Keyboard Mode", icon_keyboard, "Type on a computer: USB, Bluetooth", keyboard_mode_screen},
    {"lab", "Lab", icon_lab, "Hardware tests and meters", lab_screen},
    {"logger", "Logger", icon_logger, "Sensor readings to a CSV file", logger_screen},
    {"messenger", "Messenger", icon_messenger, "Chat and talk with Cardputers near", messenger_screen},
    {"music", "Music", icon_music, "Play MP3 and WAV files", music_screen},
    {"python", "Python", icon_python, "Type Python, see the result", python_screen},
    {"remote", "Remote", icon_remote, "IR remotes: learn and send", remote_screen},
    {"synth", "Synth", icon_synth, "Make sounds, play, record", synth_screen},
};
#define N_SYS ((int)(sizeof(SYS_APPS) / sizeof(SYS_APPS[0])))

typedef struct {
    char name[PF_APP_NAME_MAX + 1];   /* id: the file name for my apps, what run_app() takes */
    char title[33];                   /* shown: "name" in <id>.json (from the project's app.json), else the id */
    char kind[4];                     /* C / PY / ELF; "" for system apps */
    unsigned kb;
    uint32_t installed;               /* unix time */
    int8_t sys;                       /* index in SYS_APPS, -1 for my apps */
} app_ent_t;

#define G_COLS   4
#define G_ICON   32
#define G_CELL_W 60
#define G_HEAD_H 13          /* section header */
#define G_ROW_H  46          /* icon 32 + label 12 + gap */
#define G_DETAIL 111
#define G_AREA_Y 12
#define G_AREA_H (G_DETAIL - G_AREA_Y)
#define G_CACHE  12          /* user icons kept decoded */
#define C_GRID_BG PF_RGB(16, 18, 26)

typedef struct {
    app_ent_t *apps;          /* system first, then my apps */
    int n, nsys, sel, scroll;
    bool moving;
    uint16_t (*icons)[G_ICON * G_ICON];
    int16_t slot_of[G_CACHE]; /* entry index in each cache slot, -1 free */
    uint8_t slot_age[G_CACHE];
} grid_t;

/* ---- layout: CardputerIDE/config/apps.txt (system / mine / pins), with the apps on the card ---- */

#define LAYOUT_MAX 1600
static const char *layout_key(char tag)
{
    return tag == 'S' ? "system" : tag == 'U' ? "mine" : "pins";
}

/* "S:a,b\nU:c\nP:Sx\n", as the code below reads it */
static char *layout_load(void)
{
    char *s = calloc(1, LAYOUT_MAX);
    char *v = malloc(LAYOUT_MAX);
    size_t o = 0;
    for (const char *t = "SUP"; s && v && *t; t++) {
        if (appcfg_get("apps", layout_key(*t), v, LAYOUT_MAX) && v[0]) {
            o += snprintf(s + o, LAYOUT_MAX - o, "%c:%s\n", *t, v);
        }
    }
    free(v);
    return s;
}

/* the comma list after "<tag>:" in the layout, copied into out */
static void layout_line(const char *lay, char tag, char *out, size_t n)
{
    out[0] = 0;
    for (const char *p = lay; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
        if (p[0] == tag && p[1] == ':') {
            size_t l = strcspn(p + 2, "\n");
            snprintf(out, n, "%.*s", (int)l, p + 2);
            return;
        }
    }
}

static void layout_set_line(char tag, const char *val)
{
    appcfg_set("apps", layout_key(tag), val ? val : "");
}

/* position of id in a comma list, -1 if not there */
static int list_pos(const char *list, const char *id)
{
    int i = 0;
    size_t l = strlen(id);
    for (const char *p = list; *p; i++) {
        size_t w = strcspn(p, ",");
        if (w == l && !strncmp(p, id, l)) {
            return i;
        }
        p += w + (p[w] == ',');
    }
    return -1;
}

/* ---- the entries ---- */

/* <id>.json written at install: {"name": "Snake Game", "installed": 1766400000, ...}.
 * The display font is ASCII: other characters show as '?' (one per character). */
static void app_title(app_ent_t *a)
{
    strlcpy(a->title, a->name, sizeof(a->title));
    char path[96], buf[256];
    snprintf(path, sizeof(path), "%s/%s.json", PF_APP_DIR, a->name);
    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    const char *q = strstr(buf, "\"installed\"");
    if (q && (q = strchr(q, ':'))) {
        a->installed = (uint32_t)strtoul(q + 1, NULL, 10);
    }
    const char *p = strstr(buf, "\"name\"");
    if (!p || !(p = strchr(p + 6, ':')) || !(p = strchr(p, '"'))) {
        return;
    }
    char t[sizeof(a->title)];
    size_t k = 0;
    for (p++; *p && *p != '"' && k < sizeof(t) - 1; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            t[k++] = *p == 'n' || *p == 't' ? ' ' : *p == 'u' ? '?' : *p;
            if (*p == 'u') {
                for (int i = 0; i < 4 && p[1]; i++) {
                    p++;
                }
            }
        } else if (c >= 0x80) {
            if ((c & 0xC0) != 0x80) {
                t[k++] = '?';                     /* one per UTF-8 character */
            }
        } else if (c >= 0x20) {
            t[k++] = (char)c;
        }
    }
    t[k] = '\0';
    if (k) {
        strlcpy(a->title, t, sizeof(a->title));
    }
}

static const char *s_sort_list;     /* custom order for the qsort below */

static int sys_cmp(const void *a, const void *b)
{
    const app_ent_t *x = a, *y = b;
    int px = list_pos(s_sort_list, SYS_APPS[x->sys].id), py = list_pos(s_sort_list, SYS_APPS[y->sys].id);
    if (px >= 0 || py >= 0) {
        return px < 0 ? 1 : py < 0 ? -1 : px - py;      /* custom order first, the rest A-Z */
    }
    return strcasecmp(x->title, y->title);
}

static int my_cmp(const void *a, const void *b)
{
    const app_ent_t *x = a, *y = b;
    int px = list_pos(s_sort_list, x->name), py = list_pos(s_sort_list, y->name);
    if (px >= 0 && py >= 0) {
        return px - py;
    }
    if (px >= 0 || py >= 0) {
        return px < 0 ? -1 : 1;                         /* new installs (not placed yet) first */
    }
    if (x->installed != y->installed) {
        return x->installed > y->installed ? -1 : 1;    /* newest first */
    }
    return strcasecmp(x->title, y->title);
}

/* my apps into out[]; returns how many */
static int list_my_apps(app_ent_t *out, int max)
{
    int n = 0;
    DIR *dir = opendir(PF_APP_DIR);
    if (!dir) {
        return 0;
    }
    struct dirent *e;
    while ((e = readdir(dir)) && n < max) {
        size_t len = strlen(e->d_name);
        const char *kind;
        size_t ext;
        if (len > 5 && strcasecmp(e->d_name + len - 5, ".wasm") == 0) {
            kind = "C", ext = 5;
        } else if (len > 3 && strcasecmp(e->d_name + len - 3, ".py") == 0) {
            kind = "PY", ext = 3;
        } else if (len > 4 && strcasecmp(e->d_name + len - 4, ".elf") == 0) {
            kind = "ELF", ext = 4;
        } else {
            continue;
        }
        if (len - ext > PF_APP_NAME_MAX) {
            continue;
        }
        app_ent_t *a = &out[n];
        memset(a, 0, sizeof(*a));
        memcpy(a->name, e->d_name, len - ext);
        a->name[len - ext] = '\0';
        a->sys = -1;
        app_title(a);
        strcpy(a->kind, kind);
        char path[300];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", PF_APP_DIR, e->d_name);
        if (stat(path, &st) == 0) {
            a->kb = (unsigned)((st.st_size + 1023) / 1024);
            if (!a->installed) {
                a->installed = (uint32_t)st.st_mtime;
            }
        }
        n++;
    }
    closedir(dir);
    return n;
}

/* every entry, each section in its order; returns the count, *nsys the system ones */
static int list_apps(app_ent_t *out, int max, int *nsys)
{
    char *lay = layout_load();
    char *line = malloc(LAYOUT_MAX);
    int n = 0;
    for (int i = 0; i < N_SYS && n < max; i++, n++) {
        memset(&out[n], 0, sizeof(out[n]));
        strlcpy(out[n].name, SYS_APPS[i].id, sizeof(out[n].name));
        strlcpy(out[n].title, SYS_APPS[i].title, sizeof(out[n].title));
        out[n].sys = i;
    }
    *nsys = n;
    if (line) {
        layout_line(lay ? lay : "", 'S', line, LAYOUT_MAX);
        s_sort_list = line;
        qsort(out, n, sizeof(*out), sys_cmp);
    }
    int m = list_my_apps(out + n, max - n);
    if (line) {
        layout_line(lay ? lay : "", 'U', line, LAYOUT_MAX);
        s_sort_list = line;
        qsort(out + n, m, sizeof(*out), my_cmp);
    }
    s_sort_list = NULL;
    free(line);
    free(lay);
    return n + m;
}

static void save_order(const grid_t *g, bool sys)
{
    char *v = calloc(1, LAYOUT_MAX);
    if (!v) {
        return;
    }
    size_t o = 0;
    for (int i = sys ? 0 : g->nsys; i < (sys ? g->nsys : g->n) && o < LAYOUT_MAX - 40; i++) {
        o += snprintf(v + o, LAYOUT_MAX - o, "%s%s", o ? "," : "", g->apps[i].name);
    }
    layout_set_line(sys ? 'S' : 'U', v);
    free(v);
}

/* ---- pins ---- */

#define MAX_PINS 6
typedef struct {
    bool sys;
    char id[PF_APP_NAME_MAX + 1];
} pin_t;

static int pins_load(pin_t *out)
{
    char *lay = layout_load();
    char line[PF_APP_NAME_MAX * MAX_PINS + 32];
    layout_line(lay ? lay : "", 'P', line, sizeof(line));
    free(lay);
    int n = 0;
    for (char *p = line; *p && n < MAX_PINS;) {
        size_t w = strcspn(p, ",");
        if (w > 1 && (p[0] == 'S' || p[0] == 'U')) {
            out[n].sys = p[0] == 'S';
            snprintf(out[n].id, sizeof(out[n].id), "%.*s", (int)(w - 1), p + 1);
            n++;
        }
        p += w + (p[w] == ',');
    }
    return n;
}

static void pins_save(const pin_t *p, int n)
{
    char line[PF_APP_NAME_MAX * MAX_PINS + 32];
    size_t o = 0;
    for (int i = 0; i < n; i++) {
        o += snprintf(line + o, sizeof(line) - o, "%s%c%s", i ? "," : "", p[i].sys ? 'S' : 'U', p[i].id);
    }
    layout_set_line('P', line);
}

static int pin_index(const pin_t *p, int n, const app_ent_t *a)
{
    for (int i = 0; i < n; i++) {
        if (p[i].sys == (a->sys >= 0) && !strcmp(p[i].id, a->name)) {
            return i;
        }
    }
    return -1;
}

/* ---- icons ---- */

static uint16_t hsv565(int h, int s, int v)   /* h 0..359, s/v 0..255 */
{
    int region = h / 60, rem = (h % 60) * 255 / 60;
    int p = v * (255 - s) / 255, q = v * (255 - s * rem / 255) / 255, t = v * (255 - s * (255 - rem) / 255) / 255;
    int r, g, b;
    switch (region) {
    case 0: r = v, g = t, b = p; break;
    case 1: r = q, g = v, b = p; break;
    case 2: r = p, g = v, b = t; break;
    case 3: r = p, g = q, b = v; break;
    case 4: r = t, g = p, b = v; break;
    default: r = v, g = p, b = q; break;
    }
    return PF_RGB(r, g, b);
}

/* Default icon: rounded square in a colour from the name, its first letter, a corner tag. */
static void auto_icon(uint16_t *px, const app_ent_t *a)
{
    uint32_t hsh = 2166136261u;
    for (const char *c = a->title; *c; c++) {
        hsh = (hsh ^ (uint8_t)*c) * 16777619u;
    }
    uint16_t top = hsv565(hsh % 360, 170, 235), bot = hsv565(hsh % 360, 200, 170);
    const int R = 7;
    for (int y = 0; y < G_ICON; y++) {
        uint16_t c = pf_ui_blend(top, bot, y * 15 / (G_ICON - 1));
        for (int x = 0; x < G_ICON; x++) {
            int dx = x < R ? R - x : x > G_ICON - 1 - R ? x - (G_ICON - 1 - R) : 0;
            int dy = y < R ? R - y : y > G_ICON - 1 - R ? y - (G_ICON - 1 - R) : 0;
            px[y * G_ICON + x] = dx * dx + dy * dy > R * R ? ICON_KEY : c;
        }
    }
    /* letter (12x20 font, white with its own anti-aliasing) */
    char ch = a->title[0];
    if (ch >= 'a' && ch <= 'z') {
        ch -= 32;
    }
    const pf_font_t *f = &pf_font_l;
    const uint8_t *g = f->data + ((ch < 0x20 || ch > 0x7E ? '?' : ch) - 0x20) * (f->w * f->h / 2);
    int ox = (G_ICON - f->w) / 2, oy = (G_ICON - f->h) / 2 - 2;
    for (int y = 0; y < f->h; y++) {
        for (int x = 0; x < f->w; x += 2) {
            uint8_t b = *g++;
            for (int k = 0; k < 2; k++) {
                int a4 = k ? b & 15 : b >> 4;
                uint16_t *d = &px[(oy + y) * G_ICON + ox + x + k];
                if (a4 && *d != ICON_KEY) {
                    *d = pf_ui_blend(*d, PF_WHITE, a4);
                }
            }
        }
    }
    /* language tag: small dark strip at the bottom right */
    uint16_t tag = !strcmp(a->kind, "PY") ? PF_RGB(255, 214, 70) : !strcmp(a->kind, "C") ? PF_RGB(120, 190, 255) : PF_GRAY;
    for (int y = G_ICON - 7; y < G_ICON - 3; y++) {
        for (int x = G_ICON - 13; x < G_ICON - 4; x++) {
            px[y * G_ICON + x] = tag;
        }
    }
}

/* CardputerIDE/apps/<name>.icon: "CIDI", u16 w, u16 h (32x32), RGB565 little-endian */
static bool load_icon(uint16_t *px, const char *name)
{
    char path[96];
    snprintf(path, sizeof(path), "%s/%s.icon", PF_APP_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    uint8_t hdr[8];
    bool ok = fread(hdr, 1, 8, f) == 8 && (!memcmp(hdr, "CIDI", 4) || !memcmp(hdr, "CPXI", 4)) &&
              (hdr[4] | hdr[5] << 8) == G_ICON && (hdr[6] | hdr[7] << 8) == G_ICON &&
              fread(px, 2, G_ICON * G_ICON, f) == G_ICON * G_ICON;
    fclose(f);
    return ok;
}

/* a 32x32 icon for any entry: my apps' file or letter icon, system ones scaled 2x */
static void entry_icon32(uint16_t *px, const app_ent_t *a)
{
    if (a->sys >= 0) {
        const uint16_t *s = SYS_APPS[a->sys].icon;
        for (int y = 0; y < G_ICON; y++) {
            for (int x = 0; x < G_ICON; x++) {
                px[y * G_ICON + x] = s[(y / 2) * 16 + x / 2];
            }
        }
    } else if (!load_icon(px, a->name)) {
        auto_icon(px, a);
    }
}

/* ---- the grid's geometry: section headers and rows of 4 ---- */

typedef struct {
    int y;          /* in the scrolled content */
    int col;
} cell_t;

static int sec_rows(int count)
{
    return count ? (count + G_COLS - 1) / G_COLS : 1;   /* an empty section keeps one line */
}

static cell_t cell_of(const grid_t *g, int idx)
{
    cell_t c;
    if (idx < g->nsys) {
        c.y = G_HEAD_H + (idx / G_COLS) * G_ROW_H;
        c.col = idx % G_COLS;
    } else {
        int k = idx - g->nsys;
        c.y = G_HEAD_H + sec_rows(g->nsys) * G_ROW_H + G_HEAD_H + (k / G_COLS) * G_ROW_H;
        c.col = k % G_COLS;
    }
    return c;
}

static int content_h(const grid_t *g)
{
    int my = g->n - g->nsys;
    return 2 * G_HEAD_H + sec_rows(g->nsys) * G_ROW_H + (my ? sec_rows(my) * G_ROW_H : 20);
}

static void grid_scroll_to_sel(grid_t *g)
{
    cell_t c = cell_of(g, g->sel);
    int top = c.y - 3, bot = c.y + G_ROW_H;
    if (g->sel == 0 || (g->sel == g->nsys && g->sel < g->n)) {
        top -= G_HEAD_H;                        /* first row of a section: show its header */
    }
    if (top < g->scroll) {
        g->scroll = top;
    }
    if (bot > g->scroll + G_AREA_H) {
        g->scroll = bot - G_AREA_H;
    }
    int max = content_h(g) - G_AREA_H;
    if (g->scroll > max) {
        g->scroll = max;
    }
    if (g->scroll < 0) {
        g->scroll = 0;
    }
}

/* decoded icon for entry idx (cached) */
static const uint16_t *grid_icon(grid_t *g, int idx)
{
    int oldest = -1;
    for (int s = 0; s < G_CACHE; s++) {
        if (g->slot_of[s] == idx) {
            g->slot_age[s] = 0;
            return g->icons[s];
        }
    }
    for (int s = 0; s < G_CACHE && oldest < 0; s++) {
        if (g->slot_of[s] < 0) {
            oldest = s;                          /* a free slot */
        }
    }
    for (int s = 0; s < G_CACHE && oldest < 0; s++) {
        int o = 0;
        for (int t = 1; t < G_CACHE; t++) {
            if (g->slot_age[t] > g->slot_age[o]) {
                o = t;
            }
        }
        oldest = o;                              /* else the least recently used */
    }
    for (int s = 0; s < G_CACHE; s++) {
        if (g->slot_age[s] < 255) {
            g->slot_age[s]++;
        }
    }
    entry_icon32(g->icons[oldest], &g->apps[idx]);
    g->slot_of[oldest] = (int16_t)idx;
    g->slot_age[oldest] = 0;
    return g->icons[oldest];
}

static void grid_forget_icons(grid_t *g)
{
    for (int s = 0; s < G_CACHE; s++) {
        g->slot_of[s] = -1;
        g->slot_age[s] = 0;
    }
}

static void draw_text_buf(uint16_t *buf, int y0, int lines, int x, int y, const char *s, uint16_t fg, uint16_t bg)
{
    for (int k = 0; s[k]; k++) {
        char ch = s[k] < 0x20 || s[k] > 0x7E ? '?' : s[k];
        const uint8_t *gl = pf_font_s.data + (ch - 0x20) * (pf_font_s.w * pf_font_s.h / 2);
        for (int yy = 0; yy < pf_font_s.h; yy++) {
            int by = y + yy - y0;
            for (int xx = 0; xx < pf_font_s.w; xx += 2) {
                uint8_t b = *gl++;
                if (by < 0 || by >= lines) {
                    continue;
                }
                for (int q = 0; q < 2; q++) {
                    int a4 = q ? b & 15 : b >> 4;
                    int px = x + k * pf_font_s.w + xx + q;
                    if (a4 && px >= 0 && px < PF_UI_W) {
                        buf[by * PF_UI_W + px] = pf_ui_px(pf_ui_blend(bg, fg, a4));
                    }
                }
            }
        }
    }
}

typedef struct {
    grid_t *g;
    int visible[24];          /* entries on screen and their icons, fetched before drawing */
    const uint16_t *icon[24];
    int nvis;
} grid_draw_t;

static void grid_draw_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const grid_draw_t *d = ctx;
    const grid_t *g = d->g;
    const uint16_t bgp = pf_ui_px(C_GRID_BG);
    for (int i = 0; i < lines * PF_UI_W; i++) {
        buf[i] = bgp;
    }
    int base = G_AREA_Y - g->scroll;          /* content y -> screen y */
    /* section headers */
    int hy[2] = {base, base + G_HEAD_H + sec_rows(g->nsys) * G_ROW_H};
    const char *hl[2] = {"SYSTEM", "MY APPS"};
    for (int s = 0; s < 2; s++) {
        draw_text_buf(buf, y0, lines, 6, hy[s] + 1, hl[s], PF_RGB(232, 117, 24), C_GRID_BG);
        int ly = hy[s] + 7 - y0;
        if (ly >= 0 && ly < lines) {
            for (int x = 6 + (int)strlen(hl[s]) * pf_font_s.w + 6; x < PF_UI_W - 6; x++) {
                buf[ly * PF_UI_W + x] = pf_ui_px(PF_RGB(44, 48, 62));
            }
        }
    }
    if (g->n == g->nsys) {
        draw_text_buf(buf, y0, lines, 10, hy[1] + G_HEAD_H + 3, "Install apps from the WebIDE", PF_RGB(110, 116, 132), C_GRID_BG);
    }
    for (int v = 0; v < d->nvis; v++) {
        int idx = d->visible[v];
        cell_t c = cell_of(g, idx);
        int cx = c.col * G_CELL_W + G_CELL_W / 2, top = base + c.y + 2;
        bool on = idx == g->sel;
        if (on) {
            const int pl = 40, R = 8, px0 = cx - pl / 2, py0 = top - 4;
            uint16_t col = g->moving ? PF_RGB(80, 200, 120) : PF_RGB(232, 117, 24);
            for (int y = 0; y < lines; y++) {
                int sy = y0 + y - py0;
                if (sy < 0 || sy >= pl) {
                    continue;
                }
                for (int sx = 0; sx < pl; sx++) {
                    int dx = sx < R ? R - sx : sx > pl - 1 - R ? sx - (pl - 1 - R) : 0;
                    int dy = sy < R ? R - sy : sy > pl - 1 - R ? sy - (pl - 1 - R) : 0;
                    int d2 = dx * dx + dy * dy;
                    if (d2 > R * R) {
                        continue;
                    }
                    bool edge = sx < 2 || sy < 2 || sx >= pl - 2 || sy >= pl - 2 || d2 > (R - 2) * (R - 2);
                    buf[y * PF_UI_W + px0 + sx] = pf_ui_px(pf_ui_blend(C_GRID_BG, col, edge ? 15 : 4));
                }
            }
        }
        const uint16_t *ic = d->icon[v];
        for (int y = 0; y < lines; y++) {
            int sy = y0 + y - top;
            if (sy < 0 || sy >= G_ICON) {
                continue;
            }
            for (int sx = 0; sx < G_ICON; sx++) {
                uint16_t px = ic[sy * G_ICON + sx];
                if (px != ICON_KEY) {
                    buf[y * PF_UI_W + cx - G_ICON / 2 + sx] = pf_ui_px(px);
                }
            }
        }
        char lab[8];
        snprintf(lab, sizeof(lab), "%.7s", g->apps[idx].title);
        int lw = (int)strlen(lab) * pf_font_s.w;
        draw_text_buf(buf, y0, lines, cx - lw / 2, top + G_ICON + 1, lab, on ? PF_WHITE : PF_RGB(160, 166, 180), C_GRID_BG);
    }
    /* clip: nothing above the area (the title bar) */
}

static void grid_detail(const grid_t *g, const char *msg)
{
    char d[PF_UI_COLS + 1];
    if (msg) {
        snprintf(d, sizeof(d), "%s", msg);
    } else if (g->n) {
        const app_ent_t *a = &g->apps[g->sel];
        if (a->sys >= 0) {
            snprintf(d, sizeof(d), "%.30s", SYS_APPS[a->sys].about);
        } else {
            snprintf(d, sizeof(d), "%.18s  %s  %uK", a->title, a->kind, a->kb);
        }
    } else {
        d[0] = 0;
    }
    pf_ui_fill(0, G_DETAIL, PF_UI_W, 12, C_GRID_BG);
    pf_ui_text_center(G_DETAIL, &pf_font_s, PF_RGB(200, 204, 214), C_GRID_BG, d);
}

static void grid_hint(const grid_t *g)
{
    pf_ui_fill(0, 123, PF_UI_W, PF_UI_H - 123, C_GRID_BG);
    pf_ui_text_aa(0, 123, &pf_font_s, PF_RGB(110, 116, 132), C_GRID_BG,
                  g->moving ? " Arrows: move  Enter: done" : " Enter open  Tab more  Del delete");
}

static void grid_redraw(grid_t *g, bool all, const char *msg)
{
    if (all) {
        pf_ui_line(ROW_TITLE, C_FG, C_BAR, " Apps");
        s_icons_bg = C_BAR;
        draw_sys_icons(true);
        grid_hint(g);
    }
    grid_scroll_to_sel(g);
    grid_draw_t d = {.g = g};
    for (int i = 0; i < g->n && d.nvis < G_CACHE; i++) {
        cell_t c = cell_of(g, i);
        int sy = G_AREA_Y - g->scroll + c.y;
        if (sy + G_ROW_H > G_AREA_Y && sy < G_DETAIL) {
            d.visible[d.nvis] = i;
            d.icon[d.nvis] = grid_icon(g, i);
            d.nvis++;
        }
    }
    pf_ui_render(G_AREA_Y, G_AREA_H, grid_draw_cb, &d);
    grid_detail(g, msg);
}

static bool delete_app(const char *name)
{
    static const char *const ext[] = {"wasm", "py", "elf", "icon", "json"};
    int gone = 0;
    for (int e = 0; e < 5; e++) {
        char path[96];
        snprintf(path, sizeof(path), "%s/%s.%s", PF_APP_DIR, name, ext[e]);
        gone += unlink(path) == 0 && e < 3;
    }
    return gone > 0;
}

/* open an entry: a system app's screen or run my app */
static void open_entry(const app_ent_t *a)
{
    pf_ui_clear(C_BG);
    if (a->sys >= 0) {
        SYS_APPS[a->sys].run();
    } else {
        run_app(a->name);
    }
}

/* move sel by keys inside the grid; up/down cross into the other section at the same column */
static int grid_step(const grid_t *g, int sel, int dx, int dy)
{
    bool sys = sel < g->nsys;
    int lo = sys ? 0 : g->nsys, hi = sys ? g->nsys : g->n;
    int k = sel - lo;
    if (dx) {
        int t = sel + dx;
        return t >= 0 && t < g->n ? t : sel;
    }
    if (dy > 0) {
        if (k + G_COLS < hi - lo) {
            return sel + G_COLS;
        }
        if ((k / G_COLS) < (hi - lo - 1) / G_COLS) {
            return hi - 1;                      /* last row shorter */
        }
        if (sys && g->n > g->nsys) {            /* into my apps */
            int t = g->nsys + k % G_COLS;
            return t < g->n ? t : g->n - 1;
        }
        return sel;
    }
    if (k >= G_COLS) {
        return sel - G_COLS;
    }
    if (!sys && g->nsys) {                      /* up into the system section's last row */
        int last_row = (g->nsys - 1) / G_COLS, t = last_row * G_COLS + k % G_COLS;
        return t < g->nsys ? t : g->nsys - 1;
    }
    return sel;
}

static void apps_screen(void)
{
    grid_t g = {0};
    g.apps = calloc(MAX_APPS + N_SYS, sizeof(app_ent_t));
    g.icons = malloc(sizeof(*g.icons) * G_CACHE);
    if (!g.apps || !g.icons) {
        free(g.apps);
        free(g.icons);
        const char *l[] = {"out of memory"};
        message("Apps", l, 1, C_ERR);
        return;
    }
    static int last_sel;
    g.sel = last_sel;
    bool reload = true;
    const char *msg = NULL;
    while (1) {
        if (reload) {
            g.n = list_apps(g.apps, MAX_APPS + N_SYS, &g.nsys);
            if (g.sel >= g.n) {
                g.sel = g.n ? g.n - 1 : 0;
            }
            grid_forget_icons(&g);
            pf_ui_clear(C_GRID_BG);
            grid_redraw(&g, true, msg);
            msg = NULL;
            reload = false;
        }
        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(300))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            pf_ui_clear(C_GRID_BG);
            grid_redraw(&g, true, NULL);
            continue;
        }
        int old = g.sel;
        int dx = k.key == PF_KEY_RIGHT || k.key == '/' ? 1 : k.key == PF_KEY_LEFT || k.key == ',' ? -1 : 0;
        int dy = k_down(&k) ? 1 : k_up(&k) ? -1 : 0;
        if (g.moving) {
            /* move the selected app inside its section */
            if (dx || dy) {
                int t = grid_step(&g, g.sel, dx, dy);
                bool same = (t < g.nsys) == (g.sel < g.nsys);
                if (t != g.sel && same) {
                    app_ent_t tmp = g.apps[g.sel];
                    int step = t > g.sel ? 1 : -1;
                    for (int i = g.sel; i != t; i += step) {
                        g.apps[i] = g.apps[i + step];
                    }
                    g.apps[t] = tmp;
                    g.sel = t;
                    grid_forget_icons(&g);
                    grid_redraw(&g, false, NULL);
                }
            } else if (k_enter(&k) || k_back(&k) || k.key == PF_KEY_G0) {
                save_order(&g, g.sel < g.nsys);
                g.moving = false;
                grid_hint(&g);
                grid_redraw(&g, false, "Order saved");
            }
            continue;
        }
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0 || k.key == '`') {
            break;
        } else if (g.n == 0) {
            continue;
        } else if (dx || dy) {
            g.sel = grid_step(&g, g.sel, dx, dy);
        } else if (k_enter(&k)) {
            last_sel = g.sel;
            open_entry(&g.apps[g.sel]);
            reload = true;
            continue;
        } else if (k.key == PF_KEY_TAB) {
            app_ent_t *a = &g.apps[g.sel];
            pin_t pins[MAX_PINS];
            int np = pins_load(pins), pi = pin_index(pins, np, a);
            const char *items[5];
            int act[5], n = 0;
            items[n] = "Open";
            act[n++] = 0;
            items[n] = pi >= 0 ? "Unpin from Home" : "Pin to Home";
            act[n++] = 1;
            items[n] = "Move";
            act[n++] = 2;
            items[n] = "Reset this section's order";
            act[n++] = 3;
            if (a->sys < 0) {
                items[n] = "Delete";
                act[n++] = 4;
            }
            int sel = 0;
            char ttl[PF_UI_COLS + 1];
            snprintf(ttl, sizeof(ttl), "%.24s", a->title);
            pf_ui_clear(C_BG);
            int pick = list_menu(ttl, items, n, &sel, " Enter: select  Esc: back", NULL);
            pick = pick >= 0 ? act[pick] : -1;
            if (pick == 0) {
                last_sel = g.sel;
                open_entry(a);
            } else if (pick == 1) {
                if (pi >= 0) {
                    memmove(&pins[pi], &pins[pi + 1], (np - pi - 1) * sizeof(pin_t));
                    np--;
                    msg = "Unpinned from Home";
                } else if (np >= MAX_PINS) {
                    msg = "Home is full: 6 pins at most";
                } else {
                    pins[np].sys = a->sys >= 0;
                    strlcpy(pins[np].id, a->name, sizeof(pins[np].id));
                    np++;
                    msg = "Pinned to Home";
                }
                pins_save(pins, np);
            } else if (pick == 2) {
                g.moving = true;
                pf_ui_clear(C_GRID_BG);
                grid_redraw(&g, true, "Move it, then Enter");
                continue;
            } else if (pick == 3) {
                layout_set_line(a->sys >= 0 ? 'S' : 'U', NULL);
                msg = a->sys >= 0 ? "System apps: A-Z" : "My apps: newest first";
            } else if (pick == 4) {
                char q[PF_UI_COLS + 1];
                snprintf(q, sizeof(q), "delete app \"%.16s\"?", a->title);
                if (confirm("Delete", q, "(its source project is kept)")) {
                    bool ok = delete_app(a->name);
                    if (pi >= 0) {
                        memmove(&pins[pi], &pins[pi + 1], (np - pi - 1) * sizeof(pin_t));
                        pins_save(pins, np - 1);
                    }
                    msg = ok ? "Deleted" : "Delete failed";
                }
            }
            reload = true;
            continue;
        } else if ((k.key == PF_KEY_BACKSPACE || k.key == PF_KEY_DELETE) && g.apps[g.sel].sys < 0) {
            char ttl[PF_UI_COLS], q[PF_UI_COLS + 1];
            snprintf(ttl, sizeof(ttl), "Delete %.16s", g.apps[g.sel].title);
            snprintf(q, sizeof(q), "delete app \"%.16s\"?", g.apps[g.sel].title);
            pf_ui_clear(C_BG);
            if (confirm(ttl, q, "(its source project is kept)")) {
                bool ok = delete_app(g.apps[g.sel].name);
                msg = ok ? "Deleted" : "Delete failed";
            }
            reload = true;
            continue;
        }
        if (g.sel != old) {
            grid_redraw(&g, false, NULL);
        }
    }
    last_sel = g.sel;
    free(g.apps);
    free(g.icons);
}

/* ---- home's pinned items ---- */

typedef struct {
    app_ent_t ent;
    uint16_t icon16[256];
} pinned_t;

/* fill pinned[] from the saved pins that still exist; returns how many */
static int pinned_load(pinned_t *out)
{
    pin_t pins[MAX_PINS];
    int np = pins_load(pins), n = 0;
    uint16_t *big = malloc(G_ICON * G_ICON * 2);
    for (int i = 0; i < np; i++) {
        app_ent_t *a = &out[n].ent;
        memset(a, 0, sizeof(*a));
        if (pins[i].sys) {
            int s = 0;
            while (s < N_SYS && strcmp(SYS_APPS[s].id, pins[i].id)) {
                s++;
            }
            if (s == N_SYS) {
                continue;
            }
            a->sys = s;
            strlcpy(a->name, SYS_APPS[s].id, sizeof(a->name));
            strlcpy(a->title, SYS_APPS[s].title, sizeof(a->title));
            memcpy(out[n].icon16, SYS_APPS[s].icon, sizeof(out[n].icon16));
        } else {
            char path[96];
            struct stat st;
            static const char *const EXT[] = {"wasm", "py", "elf"};
            static const char *const KIND[] = {"C", "PY", "ELF"};
            int e = 0;
            for (; e < 3; e++) {
                snprintf(path, sizeof(path), "%s/%s.%s", PF_APP_DIR, pins[i].id, EXT[e]);
                if (stat(path, &st) == 0) {
                    break;
                }
            }
            if (e == 3) {
                continue;                       /* deleted since */
            }
            a->sys = -1;
            strlcpy(a->name, pins[i].id, sizeof(a->name));
            strcpy(a->kind, KIND[e]);
            a->kb = (unsigned)((st.st_size + 1023) / 1024);
            app_title(a);
            if (big) {
                entry_icon32(big, a);
                for (int y = 0; y < 16; y++) {       /* 32 -> 16: keep a pixel of each 2x2 */
                    for (int x = 0; x < 16; x++) {
                        uint16_t c = big[(y * 2) * G_ICON + x * 2];
                        if (c == ICON_KEY) {
                            c = big[(y * 2 + 1) * G_ICON + x * 2 + 1];
                        }
                        out[n].icon16[y * 16 + x] = c;
                    }
                }
            } else {
                memcpy(out[n].icon16, icon_apps, sizeof(out[n].icon16));
            }
        }
        n++;
    }
    free(big);
    return n;
}

void info_screen(const char *ttl, void (*fill)(char lines[][PF_UI_COLS + 1], int *n))
{
    title(ttl);
    clear_body();
    pf_kbd_flush();
    int top = 0;
    while (1) {
        char lines[INFO_MAX][PF_UI_COLS + 1];
        int n = 0;
        fill(lines, &n);
        if (top > n - LIST_ROWS) {
            top = n > LIST_ROWS ? n - LIST_ROWS : 0;
        }
        for (int i = 0; i < LIST_ROWS; i++) {
            char line[PF_UI_COLS + 1];
            snprintf(line, sizeof(line), " %s", top + i < n ? lines[top + i] : "");
            pf_ui_line(ROW_FIRST + i, C_FG, C_BG, line);
        }
        hint(n > LIST_ROWS ? " ;. scroll  Esc: back" : " Esc: back");
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(1000))) {
            continue;
        }
        if (k_back(&k)) {
            return;
        } else if (k_up(&k) && top > 0) {
            top--;
        } else if (k_down(&k) && top + LIST_ROWS < n) {
            top++;
        }
    }
}

/* ---------- network screens ---------- */


/* Yes/no question. Enter = yes. */
bool confirm(const char *ttl, const char *q1, const char *q2)
{
    title(ttl);
    clear_body();
    pf_ui_line(ROW_FIRST, C_WARN, C_BG, q1);
    pf_ui_line(ROW_FIRST + 1, C_FG, C_BG, q2 ? q2 : "");
    hint(" Enter: yes  Esc: no");
    pf_kbd_flush();
    while (1) {
        pf_key_t k;
        if (!pf_kbd_get(&k, portMAX_DELAY)) {
            continue;
        }
        if (k_enter(&k)) {
            return true;
        }
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0 || k.key == PF_KEY_BACKSPACE) {
            return false;
        }
    }
}

/*
 * One-line text entry (wraps over 3 rows). Returns false when cancelled.
 * Every printable key is text here, including ; . ` and Backspace edits,
 * so only Esc (fn+`) and G0 leave the field.
 */
#define TI_ROW 5
bool text_input(const char *ttl, const char *prompt, char *buf, size_t max, bool secret)
{
    bool show = !secret;
    title(ttl);
    clear_body();
    pf_ui_line(ROW_FIRST + 1, C_DIM, C_BG, prompt);
    hint(secret ? " Enter:ok Tab:show Esc:cancel" : " Enter: ok  Esc: cancel");
    pf_kbd_flush();
    size_t len = strlen(buf);
    const int w = PF_UI_COLS - 2;
    while (1) {
        char shown[3 * 28 + 2];
        size_t i;
        for (i = 0; i < len && i < sizeof(shown) - 2; i++) {
            shown[i] = show ? buf[i] : '*';
        }
        shown[i++] = '_';
        shown[i] = '\0';
        for (int r = 0; r < 3; r++) {
            char line[PF_UI_COLS + 1] = " ";
            size_t off = (size_t)r * w;
            if (off < i) {
                snprintf(line, sizeof(line), " %.*s", w, shown + off);
            }
            pf_ui_line(TI_ROW + r, PF_WHITE, C_FIELD, line);
        }
        char cnt[PF_UI_COLS + 1];
        snprintf(cnt, sizeof(cnt), "%u/%u chars%s", (unsigned)len, (unsigned)(max - 1),
                 secret ? (show ? "  (shown)" : "  (hidden)") : "");
        status(C_DIM, cnt);

        pf_key_t k;
        if (!pf_kbd_get(&k, portMAX_DELAY)) {
            continue;
        }
        if (k.key == PF_KEY_ENTER) {
            return true;
        } else if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
            return false;
        } else if (k.key == PF_KEY_BACKSPACE || k.key == PF_KEY_DELETE) {
            if (len) {
                buf[--len] = '\0';
            }
        } else if (k.key == PF_KEY_TAB) {
            if (secret) {
                show = !show;
                hint(" Enter:ok Tab:show Esc:cancel");
            }
        } else if (k.key >= 0x20 && k.key <= 0x7E && len + 1 < max) {
            buf[len++] = (char)k.key;
            buf[len] = '\0';
        }
    }
}

/* Wait for a join request to finish. Returns true when connected. */
static bool join_wait(const char *ssid, uint32_t id)
{
    char ttl[PF_UI_COLS];
    snprintf(ttl, sizeof(ttl), "Wi-Fi: %.22s", ssid);
    title(ttl);
    clear_body();
    hint(" please wait");
    static const char spin[] = "|/-\\";
    int64_t deadline = esp_timer_get_time() + 60 * 1000000LL;
    for (int t = 0;; t++) {
        pf_net_status_t st;
        pf_net_get_status(&st);
        if (st.join_done_id >= id) {
            char l1[PF_UI_COLS + 1], l2[PF_UI_COLS + 1], l3[PF_UI_COLS + 1];
            if (st.join_ok) {
                snprintf(l1, sizeof(l1), "connected");
                snprintf(l2, sizeof(l2), "ip   %s", st.ip);
                snprintf(l3, sizeof(l3), "web http://%.18s.local", st.host);
                const char *l[] = {l1, "", l2, l3, "", st.nvs_ok ? "saved on this device" : "NOT saved (NVS unavailable)"};
                message(ttl, l, 6, C_OK);
                return true;
            }
            snprintf(l1, sizeof(l1), "failed: %.22s", pf_net_reason_str(st.last_reason));
            const char *l[] = {l1, "", "check the password and that", "the network is 2.4 GHz"};
            message(ttl, l, 4, C_ERR);
            return false;
        }
        char line[PF_UI_COLS + 1];
        snprintf(line, sizeof(line), "connecting %c", spin[t % 4]);
        pf_ui_line(ROW_FIRST + 1, C_WARN, C_BG, line);
        if (esp_timer_get_time() > deadline) {
            const char *l[] = {"no answer from the network", "", "it keeps trying in the", "background"};
            message(ttl, l, 4, C_ERR);
            return false;
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(250)) && (k.key == PF_KEY_ESC || k.key == PF_KEY_G0)) {
            return false;   /* stop watching; the attempt finishes by itself */
        }
    }
}

/* Ask for a password (unless open/saved) and join. True when connected. */
static bool join_network(const char *ssid, bool open, bool use_saved)
{
    static char pass[65];
    uint32_t id;
    char ttl[PF_UI_COLS];
    snprintf(ttl, sizeof(ttl), "Wi-Fi: %.22s", ssid);
    pass[0] = '\0';
    while (1) {
        const char *p = pass;
        if (use_saved) {
            p = NULL;
        } else if (!open) {
            char prompt[PF_UI_COLS + 1];
            snprintf(prompt, sizeof(prompt), "password for %.17s", ssid);
            if (!text_input(ttl, prompt, pass, sizeof(pass), true)) {
                return false;
            }
        }
        if (pf_net_join(ssid, p, &id) != ESP_OK) {
            const char *l[] = {"cannot join", "", "password must be 8-63 chars"};
            message(ttl, l, 3, C_ERR);
            return false;
        }
        if (join_wait(ssid, id)) {
            return true;
        }
        if (open) {
            return false;
        }
        use_saved = false;   /* wrong saved password: ask */
        if (!confirm(ttl, "try another password?", NULL)) {
            return false;
        }
    }
}

static void bars(char out[5], int rssi)
{
    int n = rssi > -55 ? 4 : rssi > -67 ? 3 : rssi > -78 ? 2 : 1;
    for (int i = 0; i < 4; i++) {
        out[i] = i < n ? '#' : '.';
    }
    out[4] = '\0';
}

#define MAX_APS 20

static int s_scan_found;
static void scan_refresh(void)
{
    char st[PF_UI_COLS + 1];
    snprintf(st, sizeof(st), "%d found  * saved  o open", s_scan_found);
    status(C_DIM, st);
}

/* True when a network was joined. */
static bool scan_screen(void)
{
    static pf_net_ap_t aps[MAX_APS];
    static char labels[MAX_APS + 2][PF_UI_COLS + 1];
    const char *items[MAX_APS + 2];
    int sel = 0;

    while (1) {
        title("Wi-Fi: scan");
        clear_body();
        hint(" scanning...");
        pf_ui_line(ROW_FIRST + 1, C_WARN, C_BG, "looking for networks...");
        int n = pf_net_scan(aps, MAX_APS);
        if (n < 0) {
            const char *l[] = {"scan failed", "", "try again in a moment"};
            message("Wi-Fi: scan", l, 3, C_ERR);
            return false;
        }
        for (int i = 0; i < n; i++) {
            char b[5];
            bars(b, aps[i].rssi);
            snprintf(labels[i], sizeof(labels[i]), "%-20.20s%c%c %s", aps[i].ssid,
                     aps[i].saved ? '*' : ' ', aps[i].open ? 'o' : ' ', b);
            items[i] = labels[i];
        }
        snprintf(labels[n], sizeof(labels[n]), "[ scan again ]");
        snprintf(labels[n + 1], sizeof(labels[n + 1]), "[ hidden network ]");
        items[n] = labels[n];
        items[n + 1] = labels[n + 1];

        s_scan_found = n;
        int pick = list_menu("Wi-Fi: pick a network", items, n + 2, &sel, " Enter: join  Esc: back", scan_refresh);
        if (pick < 0) {
            return false;
        }
        if (pick == n) {
            continue;
        }
        if (pick == n + 1) {
            static char ssid[33];
            ssid[0] = '\0';
            if (text_input("Wi-Fi: hidden network", "network name (SSID)", ssid, sizeof(ssid), false) && ssid[0]) {
                return join_network(ssid, false, false);
            }
            continue;
        }
        return join_network(aps[pick].ssid, aps[pick].open, aps[pick].saved);
    }
}

static void saved_screen(void)
{
    static char ssids[PF_NET_MAX_SAVED][33];
    static char labels[PF_NET_MAX_SAVED][PF_UI_COLS + 1];
    const char *items[PF_NET_MAX_SAVED];
    int sel = 0;
    while (1) {
        int n = pf_net_saved(ssids, PF_NET_MAX_SAVED);
        if (n == 0) {
            const char *l[] = {"no saved networks", "", "use Scan & join first"};
            message("Wi-Fi: saved", l, 3, C_WARN);
            return;
        }
        pf_net_status_t st;
        pf_net_get_status(&st);
        for (int i = 0; i < n; i++) {
            bool cur = st.state == PF_NET_CONNECTED && strcmp(st.ssid, ssids[i]) == 0;
            snprintf(labels[i], sizeof(labels[i]), "%-22.22s %s", ssids[i], cur ? "<-" : "");
            items[i] = labels[i];
        }
        int pick = list_menu("Wi-Fi: saved", items, n, &sel, " Enter: options  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        static const char *const ops[] = {"Connect now", "Forget"};
        int op_sel = 0;
        char ttl[PF_UI_COLS];
        snprintf(ttl, sizeof(ttl), "Wi-Fi: %.22s", ssids[pick]);
        int op = list_menu(ttl, ops, 2, &op_sel, " Enter: select  Esc: back", NULL);
        if (op == 0) {
            join_network(ssids[pick], false, true);
        } else if (op == 1 && confirm(ttl, "forget this network?", "(password is deleted)")) {
            pf_net_forget(ssids[pick]);
        }
    }
}

/* ---------- Network: Wi-Fi, hotspot or off ---------- */

static const char *mode_label(pf_net_mode_t m)
{
    return m == PF_NET_MODE_OFF ? "Off" : m == PF_NET_MODE_HOTSPOT ? "Hotspot" : "Wi-Fi";
}

static void net_summary(char *line, size_t n, const pf_net_status_t *st)
{
    if (st->mode == PF_NET_MODE_OFF) {
        snprintf(line, n, "radio off (USB still works)");
    } else if (st->mode == PF_NET_MODE_HOTSPOT) {
        if (!st->ap_on) {
            snprintf(line, n, "starting hotspot...");
        } else if (st->ap_clients > 0) {
            snprintf(line, n, "%d device(s) connected", st->ap_clients);
        } else {
            snprintf(line, n, "unused: off in %d min", (st->ap_off_in + 59) / 60);
        }
    } else {
        switch (st->state) {
        case PF_NET_CONNECTED:  snprintf(line, n, "on %.16s %ddBm", st->ssid, st->rssi); break;
        case PF_NET_CONNECTING: snprintf(line, n, "joining %.21s", st->ssid); break;
        case PF_NET_FAILED:     snprintf(line, n, "failed: %.21s", pf_net_reason_str(st->last_reason)); break;
        case PF_NET_SEARCHING:  snprintf(line, n, "searching saved networks"); break;
        default:                snprintf(line, n, "no network yet: Scan & join"); break;
        }
    }
}

static void network_refresh(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    char line[PF_UI_COLS + 1];
    net_summary(line, sizeof(line), &st);
    bool good = (st.mode == PF_NET_MODE_WIFI && st.state == PF_NET_CONNECTED) || (st.ap_on && st.ap_clients > 0);
    status(good ? C_OK : C_DIM, line);
}

static void fill_network(char l[][PF_UI_COLS + 1], int *n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "mode:   %s", mode_label(net.mode));
    if (net.mode == PF_NET_MODE_WIFI) {
        switch (net.state) {
        case PF_NET_CONNECTED:
            snprintf(l[i++], PF_UI_COLS + 1, "on:     %.22s", net.ssid);
            snprintf(l[i++], PF_UI_COLS + 1, "ip:     %s", net.ip);
            snprintf(l[i++], PF_UI_COLS + 1, "signal: %d dBm", net.rssi);
            break;
        case PF_NET_CONNECTING: snprintf(l[i++], PF_UI_COLS + 1, "joining %.22s", net.ssid); break;
        case PF_NET_SEARCHING:  snprintf(l[i++], PF_UI_COLS + 1, "searching saved networks"); break;
        case PF_NET_FAILED:     snprintf(l[i++], PF_UI_COLS + 1, "failed: %.22s", net.ssid); break;
        default:                snprintf(l[i++], PF_UI_COLS + 1, "no saved network"); break;
        }
        if (net.last_reason && net.state != PF_NET_CONNECTED) {
            snprintf(l[i++], PF_UI_COLS + 1, "last: %.24s", pf_net_reason_str(net.last_reason));
        }
        snprintf(l[i++], PF_UI_COLS + 1, "saved networks: %d", net.saved_count);
    } else if (net.mode == PF_NET_MODE_HOTSPOT) {
        snprintf(l[i++], PF_UI_COLS + 1, "name:   %.22s", net.ap_ssid);
        snprintf(l[i++], PF_UI_COLS + 1, "pass:   %.22s", net.ap_pass);
        snprintf(l[i++], PF_UI_COLS + 1, "page:   http://" PF_NET_AP_IP);
        snprintf(l[i++], PF_UI_COLS + 1, "devices: %d", net.ap_clients);
        if (net.ap_clients == 0 && net.ap_on) {
            snprintf(l[i++], PF_UI_COLS + 1, "off in %d min if unused", (net.ap_off_in + 59) / 60);
        }
    } else {
        snprintf(l[i++], PF_UI_COLS + 1, "Wi-Fi and hotspot are off");
    }
    i++;
    snprintf(l[i++], PF_UI_COLS + 1, "USB:    %s", usb.mode != PF_USB_NETWORK ? "serial (till restart)" : usb.link_up ? "connected" : "not connected");
    snprintf(l[i++], PF_UI_COLS + 1, "name:   %.18s.local", net.host);
    snprintf(l[i++], PF_UI_COLS + 1, "storage: %s", net.nvs_ok ? "NVS (cide)" : "NOT SAVED");
    *n = i;
}

/* Wait (a few s) for the hotspot after switching to it. */
static bool wait_hotspot(void)
{
    status(C_WARN, "starting hotspot...");
    for (int i = 0; i < 40; i++) {
        pf_net_status_t st;
        pf_net_get_status(&st);
        if (st.ap_on) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    return false;
}

static void network_screen(void)
{
    int sel = 0;
    while (1) {
        pf_net_status_t st;
        pf_net_get_status(&st);
        char r[5][PF_UI_COLS + 1];
        const char *items[6];
        int n = 0, act[6];
        ui_row(r[0], sizeof(r[0]), ROW_PICK, "Wi-Fi", st.mode == PF_NET_MODE_OFF ? "Off" : "On");
        items[n] = r[0]; act[n++] = 0;
        if (st.mode == PF_NET_MODE_WIFI) {
            ui_row(r[1], sizeof(r[1]), ROW_GO, "Scan & join", NULL);
            items[n] = r[1]; act[n++] = 1;
            ui_row(r[2], sizeof(r[2]), ROW_GO, "Saved networks", NULL);
            items[n] = r[2]; act[n++] = 2;
        }
        ui_row(r[3], sizeof(r[3]), ROW_GO, "Status", NULL);
        items[n] = r[3]; act[n++] = 4;
        ui_row(r[4], sizeof(r[4]), ROW_GO, "Diagnostics", NULL);   /* scan, signal, ping, speed... */
        items[n] = r[4]; act[n++] = 5;
        if (sel >= n) {
            sel = 0;
        }
        int pick = list_menu("Network", items, n, &sel, " Enter: open  Esc: back", network_refresh);
        if (pick < 0) {
            return;
        }
        switch (act[pick]) {
        case 0:
            /* Wi-Fi on/off (the hotspot is started from WebIDE) */
            pf_net_set_mode(st.mode == PF_NET_MODE_OFF ? PF_NET_MODE_WIFI : PF_NET_MODE_OFF);
            if (st.mode == PF_NET_MODE_OFF && st.saved_count == 0) {
                scan_screen();
            }
            break;
        case 1: scan_screen(); break;
        case 2: saved_screen(); break;
        case 5: tools_wifi_screen(); break;
        default: info_screen("Network: status", fill_network); break;
        }
    }
}

/* ---------- WebIDE: how to reach the IDE ---------- */

static void web_password_set(void)
{
    static char pw[33], pw2[33];
    pw[0] = pw2[0] = '\0';
    if (!text_input("WebIDE: password", "new web IDE password", pw, sizeof(pw), true)) {
        return;
    }
    if (strlen(pw) < 4) {
        const char *l[] = {"too short", "", "use at least 4 characters"};
        message("WebIDE: password", l, 3, C_ERR);
        return;
    }
    if (!text_input("WebIDE: password", "type it again", pw2, sizeof(pw2), true)) {
        return;
    }
    if (strcmp(pw, pw2) != 0) {
        const char *l[] = {"the two do not match", "", "nothing changed"};
        message("WebIDE: password", l, 3, C_ERR);
        return;
    }
    esp_err_t err = pf_auth_set_password(pw);
    const char *ok[] = {"password set", "", "the web IDE asks for it now;", "open sessions were signed out"};
    const char *bad[] = {"could not save", "", "(settings storage unavailable)"};
    message("WebIDE: password", err == ESP_OK ? ok : bad, err == ESP_OK ? 4 : 3, err == ESP_OK ? C_OK : C_ERR);
    memset(pw, 0, sizeof(pw));
    memset(pw2, 0, sizeof(pw2));
}

/* Rename <name>.local (the address of the WebIDE) */
static void webide_address(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    static char name[32];
    strlcpy(name, st.host, sizeof(name));
    if (!text_input("WebIDE: address", "name before .local", name, sizeof(name), false)) {
        return;
    }
    esp_err_t err = pf_net_set_host(name);
    if (err == ESP_ERR_INVALID_ARG) {
        const char *l[] = {"not a valid name", "", "use a-z, 0-9 and -", "(1-31 characters)"};
        message("WebIDE: address", l, 4, C_ERR);
        return;
    }
    char l2[PF_UI_COLS + 1];
    pf_net_get_status(&st);
    snprintf(l2, sizeof(l2), "http://%.18s.local", st.host);
    const char *l[] = {"address changed", "", l2, "", "old browser tabs need the", "new address"};
    message("WebIDE: address", l, 6, C_OK);
}

/* Set up one way to reach the IDE: 0 USB, 1 Wi-Fi, 2 hotspot. */
static void webui_password_menu(void)
{
    int sel = 0;
    while (1) {
        bool locked = pf_auth_required();
        if (!locked) {
            web_password_set();
            return;
        }
        char r0[PF_UI_COLS + 1], r1[PF_UI_COLS + 1];
        ui_row(r0, sizeof(r0), ROW_GO, "Change password", NULL);
        ui_row(r1, sizeof(r1), ROW_GO, "Remove password", NULL);
        const char *items[] = {r0, r1};
        int pick = list_menu("WebIDE: password", items, 2, &sel, " Enter: select  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            web_password_set();
            return;
        }
        if (confirm("WebIDE: password", "remove the web password?", "(anyone on the network can edit)")) {
            pf_auth_set_password(NULL);
            return;
        }
    }
}

/* ---- WebIDE mode ----
 * The web server (HTTP + mDNS) runs only while the WebIDE screen is open on the
 * Cardputer and a way to connect was picked. Leaving the screen stops it (Wi-Fi
 * stays joined; a hotspot started for it goes off). While it runs there is no deep
 * sleep, and it keeps running until Esc.
 */

#define IDE_NVS_NS     "cide"
#define IDE_BROWSER_US (15 * 1000000LL)     /* a request this recent = a browser is on */

enum { VIA_WIFI, VIA_HOTSPOT, VIA_USB };
static const char *const s_via_name[] = {"Wi-Fi", "Hotspot", "USB"};

static uint8_t ide_nvs_get(const char *key, uint8_t def)
{
    nvs_handle_t h;
    uint8_t v = def;
    if (nvs_open(IDE_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, key, &v);
        nvs_close(h);
    }
    return v;
}

static void ide_nvs_set(const char *key, int v)       /* v < 0: erase */
{
    nvs_handle_t h;
    if (nvs_open(IDE_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (v < 0) {
            nvs_erase_key(h, key);
        } else {
            nvs_set_u8(h, key, (uint8_t)v);
        }
        nvs_commit(h);
        nvs_close(h);
    }
}

/* Wi-Fi: join a saved network if one is around (up to 20 s), else scan. */
static bool ide_wifi_ready(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    if (st.mode != PF_NET_MODE_WIFI) {
        pf_net_set_mode(PF_NET_MODE_WIFI);
    }
    if (st.mode == PF_NET_MODE_WIFI && st.state == PF_NET_CONNECTED) {
        return true;
    }
    if (st.saved_count > 0) {
        title("WebIDE: Wi-Fi");
        clear_body();
        hint(" Esc: back");
        pf_ui_line(ROW_FIRST + 1, C_WARN, C_BG, "joining a saved network...");
        pf_kbd_flush();
        for (int t = 0; t < 80; t++) {
            pf_net_get_status(&st);
            if (st.state == PF_NET_CONNECTED) {
                return true;
            }
            pf_key_t k;
            if (pf_kbd_get(&k, pdMS_TO_TICKS(250)) && k_back(&k)) {
                return false;
            }
        }
    }
    if (!scan_screen()) {
        return false;
    }
    pf_net_get_status(&st);
    return st.state == PF_NET_CONNECTED;
}

/* One body line: draw only when it changed. */
static char s_ide_lines[LIST_ROWS][PF_UI_COLS + 1];
static uint16_t s_ide_colors[LIST_ROWS];

static void ide_line(int i, uint16_t c, const char *fmt, ...)
{
    char buf[PF_UI_COLS + 1];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (strcmp(buf, s_ide_lines[i]) != 0 || c != s_ide_colors[i]) {
        strlcpy(s_ide_lines[i], buf, sizeof(s_ide_lines[i]));
        s_ide_colors[i] = c;
        pf_ui_line(ROW_FIRST + i, c, C_BG, buf);
    }
}

static void ide_redraw_all(int via)
{
    char ttl[PF_UI_COLS + 1];
    snprintf(ttl, sizeof(ttl), "WebIDE: %s", s_via_name[via]);
    title(ttl);
    clear_body();
    hint(" Esc: stop WebIDE");
    memset(s_ide_lines, 0, sizeof(s_ide_lines));
    memset(s_ide_colors, 0, sizeof(s_ide_colors));
}

/* Returns false when it can't go on (hotspot turned itself off). */
/* "a.b.c.d" -> network order, as pf_http_last_local_ip() gives it */
static uint32_t ip4_of(const char *s)
{
    unsigned a = 0, b = 0, c = 0, d = 0;
    sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d);
    return a | b << 8 | c << 16 | (uint32_t)d << 24;
}

static bool ide_draw_body(int via, int tick)
{
    static int64_t usb_wait;            /* since when the cable is not seen */
    pf_net_status_t st;
    pf_net_get_status(&st);
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    int n = 0;
    bool up = false;
    if (via == VIA_WIFI) {
        if (st.mode == PF_NET_MODE_WIFI && st.state == PF_NET_CONNECTED) {
            ide_line(n++, C_DIM, "Open in a browser:");
            ide_line(n++, C_INFO, "  http://%s", st.ip);
            ide_line(n++, C_FG, "  http://%.18s.local", st.host);
            ide_line(n++, C_FG, "");
            ide_line(n++, C_DIM, "Wi-Fi  %.23s", st.ssid);
            up = true;
        } else {
            ide_line(n++, C_WARN, "Wi-Fi connection lost");
            ide_line(n++, C_FG, "reconnecting %c", "|/-\\"[tick % 4]);
        }
    } else if (via == VIA_HOTSPOT) {
        if (!st.ap_on) {
            return false;
        }
        ide_line(n++, C_DIM, "1. Join this Wi-Fi:");
        ide_line(n++, C_INFO, "   %.27s", st.ap_ssid);
        ide_line(n++, C_FG, "   password  %.17s", st.ap_pass);
        ide_line(n++, C_DIM, "2. Open in a browser:");
        ide_line(n++, C_INFO, "   http://" PF_NET_AP_IP);
        up = true;
    } else {
        if (usb.link_up) {
            usb_wait = 0;
            ide_line(n++, C_DIM, "Open in a browser:");
            ide_line(n++, C_INFO, "  http://%.18s.local", st.host);
            ide_line(n++, C_FG, "  http://" PF_USB_IP);
            up = true;
        } else {
            ide_line(n++, C_WARN, "Plug a USB-C cable into");
            ide_line(n++, C_WARN, "your computer");
            ide_line(n++, C_FG, "");
            ide_line(n++, C_DIM, "Mac, Linux, iPad, Android:");
            ide_line(n++, C_DIM, "no driver needed");
            if (!usb_wait) {
                usb_wait = esp_timer_get_time();
            }
            if (esp_timer_get_time() - usb_wait > 10000000) {
                /* some tablets only see it when it runs on the cable's power */
                ide_line(n++, C_INFO, "Not seen? On a tablet, set");
                ide_line(n++, C_INFO, "the power switch to OFF");
            }
        }
    }
    while (n < LIST_ROWS - 1) {
        ide_line(n++, C_FG, "");
    }
    /* last body row: how it ends */
    ide_line(n, C_DIM, "Esc: stop WebIDE");
    /* status row: is a browser on it? */
    int64_t last = pf_http_last_request_us();
    if (!up) {
        status(C_DIM, via == VIA_USB ? "waiting for the computer..." : "waiting for the network...");
    } else if (last && esp_timer_get_time() - last < IDE_BROWSER_US) {
        uint32_t ip = pf_http_last_local_ip();
        status(C_OK, ip == ip4_of(PF_USB_IP) ? "* browser connected (USB)"
                     : ip == ip4_of(PF_NET_AP_IP) ? "* browser connected (hotspot)"
                     : ip ? "* browser connected (Wi-Fi)" : "* browser connected");
    } else {
        status(C_DIM, "waiting for a browser...");
    }
    return true;
}

/* WebIDE mode itself: server on, no deep sleep, until Esc. */
static void webide_run(int via)
{
    pf_net_mode_t back_mode = pf_net_saved_mode();
    if (via == VIA_HOTSPOT) {
        pf_net_set_mode(PF_NET_MODE_HOTSPOT);
        if (!wait_hotspot()) {
            const char *l[] = {"the hotspot did not start", "", "try again in a moment"};
            message("WebIDE: Hotspot", l, 3, C_ERR);
            pf_net_set_mode(back_mode);
            return;
        }
    }
    pf_power_activity();
    pf_power_hold(true);
    pf_net_set_services(true);
    ESP_LOGI(TAG, "WebIDE on (%s)", s_via_name[via]);

    ide_redraw_all(via);
    pf_kbd_flush();
    bool app_on_screen = false;
    const char *why = NULL;
    for (int tick = 0;; tick++) {
        pf_runner_status_t run;
        pf_runner_get_status(&run);
        if (run.state == PF_RUN_RUNNING && !strcmp(run.app, PF_REPL_APP)) {
            python_attach();                /* the WebIDE's PYTHON panel: the same terminal here */
            ide_redraw_all(via);
            continue;
        }
        if (run.state == PF_RUN_RUNNING) {
            /* an app started from the IDE owns the screen; Esc / G0 held stops it */
            app_on_screen = true;
            pf_key_t k;
            if (pf_kbd_get(&k, pdMS_TO_TICKS(100)) && ui_app_stop_key(&k)) {
                pf_runner_request_stop();
            }
            continue;
        }
        if (app_on_screen) {
            app_on_screen = false;
            pf_power_wake();
            ide_redraw_all(via);
        }
        if (!ide_draw_body(via, tick)) {
            why = "the hotspot went off (unused)";
            break;
        }
        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(500))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            ide_redraw_all(via);
            continue;
        }
        if (k_back(&k)) {
            int64_t last = pf_http_last_request_us();
            bool busy = last && esp_timer_get_time() - last < IDE_BROWSER_US;
            if (!busy || confirm("WebIDE", "stop WebIDE?", "(the browser disconnects)")) {
                break;
            }
            ide_redraw_all(via);
        }
    }

    pf_net_set_services(false);
    pf_power_hold(false);
    if (via == VIA_HOTSPOT) {
        pf_net_set_mode(back_mode);      /* hotspot off, back to Wi-Fi or Off */
    }
    ESP_LOGI(TAG, "WebIDE off%s%s", why ? ": " : "", why ? why : "");
    if (why) {
        const char *l[] = {"WebIDE stopped:", why, "", "open WebIDE again to restart"};
        message("WebIDE", l, 4, C_WARN);
    }
}

static void webide_start(int via)
{
    if (via == VIA_WIFI) {
        if (ide_wifi_ready()) {
            webide_run(VIA_WIFI);
        }
    } else if (via == VIA_HOTSPOT) {
        webide_run(VIA_HOTSPOT);
    } else {
        pf_usb_status_t u;
        pf_usb_get_status(&u);
        if (u.mode != PF_USB_NETWORK) {
            if (confirm("WebIDE: USB", "USB is serial until a restart", "Restart now?")) {
                ide_nvs_set("ide_boot", VIA_USB);   /* come back straight into WebIDE */
                status(C_WARN, "restarting...");
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
            return;
        }
        webide_run(VIA_USB);
    }
}

static void webide_settings(void)
{
    int sel = 0;
    while (1) {
        pf_net_status_t st;
        pf_net_get_status(&st);
        char r0[PF_UI_COLS + 1], r1[PF_UI_COLS + 1];
        ui_row(r0, sizeof(r0), ROW_GO, "Address", st.host);
        ui_row(r1, sizeof(r1), ROW_GO, "Password", pf_auth_required() ? "on" : "off");
        const char *items[] = {r0, r1};
        int pick = list_menu("WebIDE: settings", items, 2, &sel, " Enter: open  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            webide_address();
        } else {
            webui_password_menu();
        }
    }
}

/* tile order on screen: Hotspot | Wi-Fi | USB (Wi-Fi in the middle) */
static const int s_tile_via[3] = {VIA_HOTSPOT, VIA_WIFI, VIA_USB};
#define T_Y      18
#define T_H      58
#define T_W      68
#define T_STATUS 83
#define T_SET_Y  99
#define T_HINT   123

static void webide_tiles(int sel)
{
    static const uint16_t *const icons[3] = {icon_hotspot, icon_wifi, icon_usb};
    static const char *const names[3] = {"Hotspot", "Wi-Fi", "USB"};
    ui_btn_t b[3];
    for (int i = 0; i < 3; i++) {
        b[i] = (ui_btn_t){.x = 44 + i * 76 - T_W / 2, .y = T_Y, .w = T_W, .h = T_H, .sel = sel == i,
                          .icon = icons[i], .isize = 32, .icon_dy = 22};
    }
    ui_buttons_render(T_Y - 2, T_H + 4, b, 3);
    for (int i = 0; i < 3; i++) {
        int n = (int)strlen(names[i]);
        pf_ui_text_aa(44 + i * 76 - n * pf_font_s.w / 2, T_Y + 41, &pf_font_s, sel == i ? PF_WHITE : C_FG,
                      ui_btn_face(sel == i), names[i]);
    }
    ui_btn_t s = {.x = 70, .y = T_SET_Y, .w = 100, .h = 20, .sel = sel == 3,
                  .icon = icon_settings, .isize = 16, .icon_dy = 10, .icon_dx = 16};
    ui_buttons_render(T_SET_Y - 1, 22, &s, 1);
    pf_ui_text_aa(70 + 30, T_SET_Y + 4, &pf_font_s, sel == 3 ? PF_WHITE : C_FG, ui_btn_face(sel == 3), "Settings");
    pf_ui_text_center(T_HINT, &pf_font_s, C_DIM, C_BG,
                      sel == 3 ? "Enter: address, password" : "Enter: start   arrows: move");
}

/* one line under the tiles, for the selected way */
static void webide_tile_status(int sel)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    char line[PF_UI_COLS + 1] = "";
    uint16_t c = C_DIM;
    switch (sel) {
    case 0:
        snprintf(line, sizeof(line), "Phones join the Cardputer");
        break;
    case 1:
        if (st.mode == PF_NET_MODE_WIFI && st.state == PF_NET_CONNECTED) {
            snprintf(line, sizeof(line), "Connected: %.18s", st.ssid);
            c = C_OK;
        } else if (st.mode != PF_NET_MODE_WIFI) {
            snprintf(line, sizeof(line), "Wi-Fi is off: Enter turns it on");
        } else if (st.saved_count == 0) {
            snprintf(line, sizeof(line), "No network yet: Enter to scan");
        } else {
            snprintf(line, sizeof(line), "Not connected: Enter to join");
        }
        break;
    case 2:
        if (usb.mode != PF_USB_NETWORK) {
            snprintf(line, sizeof(line), "Serial until a restart");
            c = C_WARN;
        } else if (usb.link_up) {
            snprintf(line, sizeof(line), "Connected to a computer");
            c = C_OK;
        } else {
            snprintf(line, sizeof(line), "Plug a USB cable in");
        }
        break;
    default:
        break;
    }
    pf_ui_text_center(T_STATUS, &pf_font_s, c, C_BG, line);
}

/*
 * Three ways in as buttons (Hotspot | Wi-Fi | USB), one status line for the
 * selected one, and a Settings button (address, password) below.
 */
static void webui_screen(void)
{
    int sel = 1;                          /* Wi-Fi (the middle button) first */
    int tile = sel;
    while (1) {
        title("WebIDE");
        clear_body();
        pf_ui_fill(0, PF_UI_ROWS * PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROWS * PF_UI_ROW_H, C_BG);
        webide_tiles(sel);
        webide_tile_status(sel);
        pf_kbd_flush();
        int go = -1;
        int64_t next = esp_timer_get_time() + 1000000;
        while (go < 0) {
            pf_key_t k;
            if (!pf_kbd_get(&k, pdMS_TO_TICKS(250))) {
                draw_sys_icons(false);
                if (esp_timer_get_time() >= next) {
                    webide_tile_status(sel);
                    next = esp_timer_get_time() + 1000000;
                }
                continue;
            }
            int was = sel;
            if (k_back(&k)) {
                return;
            } else if (k_left(&k) && sel < 3 && sel > 0) {
                sel--;
            } else if (k_right(&k) && sel < 2) {
                sel++;
            } else if (k_down(&k) && sel < 3) {
                tile = sel;
                sel = 3;
            } else if (k_up(&k) && sel == 3) {
                sel = tile;
            } else if (k_enter(&k)) {
                go = sel;
            } else if (k.key >= '1' && k.key <= '3') {
                go = k.key - '1';
            } else if (k.key == '4') {
                go = 3;
            }
            if (sel != was) {
                webide_tiles(sel);
                webide_tile_status(sel);
            }
        }
        if (go == 3) {
            webide_settings();
        } else {
            sel = go;
            webide_start(s_tile_via[go]);
        }
    }
}

static void fill_about(char l[][PF_UI_COLS + 1], int *n)
{
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *part = esp_ota_get_running_partition();
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "CardputerIDE %s", app->version);
    snprintf(l[i++], PF_UI_COLS + 1, "ESP-IDF %s", app->idf_ver);
    snprintf(l[i++], PF_UI_COLS + 1, "part %.8s @0x%06lx %luK", part->label,
             (unsigned long)part->address, (unsigned long)(part->size / 1024));
    snprintf(l[i++], PF_UI_COLS + 1, "heap %uK  exec %uK", (unsigned)heap_kb(),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_EXEC) / 1024));
    snprintf(l[i++], PF_UI_COLS + 1, "i2c %s  kbd %s  sd %s", s_ctx->i2c_ok ? "ok" : "ERR",
             s_ctx->kbd_ok ? "ok" : "ERR", s_ctx->sd_ok ? "ok" : "ERR");
    if (s_ctx->sd_ok) {
        snprintf(l[i++], PF_UI_COLS + 1, "sd %lu MB", (unsigned long)s_ctx->sd_mb);
    }
    snprintf(l[i++], PF_UI_COLS + 1, "reset: %.23s", pf_reset_reason_str(s_ctx->crash.reason));
    if (s_ctx->crash.crashed) {
        snprintf(l[i++], PF_UI_COLS + 1, "crash at %.21s", s_ctx->crash.where[0] ? s_ctx->crash.where : "?");
    }
    pf_battery_t b;
    pf_board_battery(&b);
    if (b.present) {
        snprintf(l[i++], PF_UI_COLS + 1, "battery %d%% %d.%02dV%s", b.pct, b.mv / 1000, (b.mv % 1000) / 10,
                 b.charging ? " charging" : b.usb ? " on USB" : "");
    } else {
        snprintf(l[i++], PF_UI_COLS + 1, "battery: none%s", b.usb ? " (USB power)" : "");
    }
    pf_usb_status_t usb;
    pf_usb_get_status(&usb);
    snprintf(l[i++], PF_UI_COLS + 1, "usb %s%s", usb.mode == PF_USB_NETWORK ? "network " PF_USB_IP : "serial",
             usb.link_up ? " up" : usb.connected ? " host" : "");
    snprintf(l[i++], PF_UI_COLS + 1, "uptime %llus", (unsigned long long)(esp_timer_get_time() / 1000000));
    *n = i;
}

/* ---------- Settings > Check for updates ---------- */

/* wait for the update worker, showing what it does; false if Esc */
static bool upd_wait(const char *ttl)
{
    int64_t t_end = esp_timer_get_time() + 15LL * 60 * 1000000;
    pf_kbd_flush();
    while (esp_timer_get_time() < t_end) {
        pf_update_status_t u;
        pf_update_get_status(&u);
        if (u.state == PF_UPD_DONE || u.state == PF_UPD_ERROR || u.state == PF_UPD_IDLE) {
            return true;
        }
        char l[PF_UI_COLS + 1];
        pf_ui_line(ROW_FIRST + 1, C_FG, C_BG, u.state == PF_UPD_CHECKING ? " checking for updates..." : " downloading");
        snprintf(l, sizeof(l), " %.28s", u.what);
        pf_ui_line(ROW_FIRST + 2, C_DIM, C_BG, u.state == PF_UPD_DOWNLOADING ? l : "");
        if (u.state == PF_UPD_DOWNLOADING && u.total) {
            int w = (int)((uint64_t)u.done * 220 / u.total);
            pf_ui_fill(10, ROW_FIRST * PF_UI_ROW_H + 3 * PF_UI_ROW_H + 3, 220, 6, PF_DKGRAY);
            pf_ui_fill(10, ROW_FIRST * PF_UI_ROW_H + 3 * PF_UI_ROW_H + 3, w, 6, PF_ORANGE);
            snprintf(l, sizeof(l), " %lu / %lu KB", (unsigned long)(u.done / 1024), (unsigned long)(u.total / 1024));
            pf_ui_line(ROW_FIRST + 5, C_DIM, C_BG, l);
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(200)) && k_back(&k) && u.state == PF_UPD_CHECKING) {
            return false;
        }
    }
    return false;
}

static void updates_screen(void)
{
    const char *ttl = "Updates";
    pf_net_status_t net;
    pf_net_get_status(&net);
    if (net.state != PF_NET_CONNECTED) {
        const char *l[] = {"needs Wi-Fi with internet", "", "join a network in Wi-Fi first"};
        message(ttl, l, 3, C_WARN);
        return;
    }
    title(ttl);
    clear_body();
    hint(" Esc: back");
    if (pf_update_request(PF_UPD_CHECK) != ESP_OK) {
        status(C_WARN, " busy: try again in a moment");
    }
    if (!upd_wait(ttl)) {
        return;
    }
    while (1) {
        pf_update_status_t u;
        pf_update_get_status(&u);
        if (!u.checked) {
            const char *l[] = {"update check failed", "", u.msg};
            message(ttl, l, 3, C_ERR);
            return;
        }
        char l1[PF_UI_COLS + 1], l2[PF_UI_COLS + 1], l3[PF_UI_COLS + 1], o1[PF_UI_COLS + 1];
        snprintf(l1, sizeof(l1), "firmware %s -> %s", u.current, u.latest);
        snprintf(l2, sizeof(l2), "web IDE  %s -> %s", u.www[0] ? u.www : "none", u.latest);
        snprintf(l3, sizeof(l3), "%s", u.state == PF_UPD_ERROR ? u.msg : "");
        snprintf(o1, sizeof(o1), "Update all to %s", u.latest);
        const char *items[] = {o1, "Update web IDE only", "Check again"};
        title(ttl);
        clear_body();
        int sel = 0;
        /* info rows above the menu: reuse list_menu with a 3-line header */
        pf_ui_line(ROW_FIRST, u.fw_newer ? C_OK : C_FG, C_BG, l1);
        pf_ui_line(ROW_FIRST + 1, u.www_stale ? C_OK : C_FG, C_BG, l2);
        pf_ui_line(ROW_FIRST + 2, C_ERR, C_BG, l3);
        hint(" Enter: select  Esc: back");
        int top = ROW_FIRST + 4;
        pf_kbd_flush();
        while (1) {
            for (int i = 0; i < 3; i++) {
                char line[PF_UI_COLS + 1];
                snprintf(line, sizeof(line), " %s", items[i]);
                list_row(top + i, line, i == sel);
            }
            pf_key_t k;
            if (!pf_kbd_get(&k, pdMS_TO_TICKS(250))) {
                draw_sys_icons(false);
                continue;
            }
            if (k_up(&k) && sel > 0) {
                sel--;
            } else if (k_down(&k) && sel < 2) {
                sel++;
            } else if (k_back(&k)) {
                return;
            } else if (k_enter(&k)) {
                break;
            }
        }
        int what = sel == 0 ? (u.fw_newer ? PF_UPD_WWW | PF_UPD_FW : PF_UPD_WWW) : sel == 1 ? PF_UPD_WWW : PF_UPD_CHECK;
        if (sel == 0 && !u.fw_newer && !u.www_stale) {
            const char *l[] = {"already up to date", "", l1, l2};
            message(ttl, l, 4, C_OK);
            return;
        }
        title(ttl);
        clear_body();
        hint(what & PF_UPD_FW ? " restarts when done" : " please wait");
        if (pf_update_request(what) == ESP_OK) {
            upd_wait(ttl);
        }
        pf_update_get_status(&u);
        if (u.reboot_pending) {
            status(C_OK, " restarting...");
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
        if (what != PF_UPD_CHECK) {
            const char *l[] = {u.state == PF_UPD_ERROR ? "update failed" : "done", "", u.msg};
            message(ttl, l, 3, u.state == PF_UPD_ERROR ? C_ERR : C_OK);
        }
    }
}

/* ---------- Settings > Display & power ---------- */

static const uint16_t TIMES[] = {0, 30, 60, 120, 300, 600, 1800, 3600};
#define NTIMES (sizeof(TIMES) / sizeof(TIMES[0]))

static void fmt_time(char *out, size_t n, uint16_t s)
{
    if (!s) {
        snprintf(out, n, "never");
    } else if (s < 60) {
        snprintf(out, n, "%u s", s);
    } else if (s < 3600) {
        snprintf(out, n, "%u min", s / 60);
    } else {
        snprintf(out, n, "%u h", s / 3600);
    }
}

static uint16_t next_time(uint16_t cur, int dir)
{
    if (dir < 0) {
        for (int i = (int)NTIMES - 1; i >= 0; i--) {
            if (TIMES[i] < cur) {
                return TIMES[i];
            }
        }
        return TIMES[NTIMES - 1];
    }
    for (size_t i = 0; i < NTIMES; i++) {
        if (TIMES[i] > cur) {
            return TIMES[i];
        }
    }
    return TIMES[0];
}

static void display_screen(void)
{
    static const uint8_t DIMS[] = {0, 10, 25, 40, 60};
    int sel = 0;
    while (1) {
        pf_power_cfg_t c;
        pf_power_get(&c);
        char l[6][PF_UI_COLS + 1], t[16];
        snprintf(t, sizeof(t), "%u%%", c.bright);
        ui_row(l[0], sizeof(l[0]), ROW_PICK, "Brightness", t);
        snprintf(t, sizeof(t), "%u%%", c.dim_bright);
        ui_row(l[1], sizeof(l[1]), ROW_PICK, "Dimmed", t);
        fmt_time(t, sizeof(t), c.t_dim);
        ui_row(l[2], sizeof(l[2]), ROW_PICK, "Dim after", t);
        fmt_time(t, sizeof(t), c.t_off);
        ui_row(l[3], sizeof(l[3]), ROW_PICK, "Screen off", t);
        fmt_time(t, sizeof(t), c.t_sleep);
        ui_row(l[4], sizeof(l[4]), ROW_PICK, "Sleep after", t);
        ui_row(l[5], sizeof(l[5]), ROW_GO, "Sleep now", NULL);
        const char *items[] = {l[0], l[1], l[2], l[3], l[4], l[5]};
        int pick = list_menu("Display & power", items, 6, &sel, " Enter/<>: change  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        switch (pick) {
        case 0:
            if (ui_list_dir() > 0) {
                c.bright = c.bright >= 100 ? 10 : (c.bright / 10 + 1) * 10;
            } else {
                c.bright = c.bright <= 10 ? 100 : (c.bright - 1) / 10 * 10;
            }
            break;
        case 1: {
            const int nd = (int)sizeof(DIMS);
            int i = 0;
            while (i < nd && DIMS[i] < c.dim_bright) {
                i++;
            }
            bool exact = i < nd && DIMS[i] == c.dim_bright;
            if (ui_list_dir() > 0) {
                i = exact ? i + 1 : i;
                c.dim_bright = DIMS[i < nd ? i : 0];
            } else {
                i = i - 1;
                c.dim_bright = DIMS[i >= 0 ? i : nd - 1];
            }
            break;
        }
        case 2: c.t_dim = next_time(c.t_dim, ui_list_dir()); break;
        case 3: c.t_off = next_time(c.t_off, ui_list_dir()); break;
        case 4: c.t_sleep = next_time(c.t_sleep, ui_list_dir()); break;
        default: {
            const char *m[] = {"Going to sleep", "", "Press G0 to wake it up"};
            title("Display & power");
            clear_body();
            for (int i = 0; i < 3; i++) {
                pf_ui_line(ROW_FIRST + i, i ? C_FG : C_WARN, C_BG, m[i]);
            }
            pf_power_sleep_now();
            vTaskDelay(portMAX_DELAY);
        }
        }
        pf_power_set(&c);
    }
}

/* a short tone at the new volume (Settings > Volume) */
static void volume_beep(void)
{
    tools_audio_t au;
    if (pf_volume_get() && tools_audio_open(&au, true, 16000, NULL)) {
        tools_audio_tone(&au, 880, 70, 9000);
        tools_audio_close(&au);
    }
}

static void settings_screen(void)
{
    int sel = 0;
    while (1) {
        char r[11][PF_UI_COLS + 1];
        ui_row(r[0], sizeof(r[0]), ROW_GO, "Network", NULL);
        ui_row(r[1], sizeof(r[1]), ROW_GO, "Display & power", NULL);
        char vol[8];
        snprintf(vol, sizeof(vol), pf_volume_get() ? "%d%%" : "Mute", pf_volume_get());
        ui_row(r[2], sizeof(r[2]), ROW_PICK, "Volume", vol);
        char tz[16];
        ui_tz_name(tz, sizeof(tz));
        ui_row(r[3], sizeof(r[3]), ROW_PICK, "Time zone", tz);
        char as[24];
        ui_autostart_name(as, sizeof(as));
        ui_row(r[4], sizeof(r[4]), ROW_GO, "Auto start", as[0] ? as : "Off");
        ui_row(r[5], sizeof(r[5]), ROW_GO, "System monitor", NULL);
        ui_row(r[6], sizeof(r[6]), ROW_GO, "Check for updates", NULL);
        ui_row(r[7], sizeof(r[7]), ROW_GO, "Run self-test", NULL);
        ui_row(r[8], sizeof(r[8]), ROW_GO, "Reboot", NULL);
        ui_row(r[9], sizeof(r[9]), ROW_GO, "Reboot to USB serial", NULL);
        ui_row(r[10], sizeof(r[10]), ROW_GO, "About", NULL);
        const char *items[11];
        for (int i = 0; i < 11; i++) {
            items[i] = r[i];
        }
        int pick = list_menu("Settings", items, 11, &sel, " Enter: select  Esc: back", NULL);
        switch (pick) {
        case -1:
            return;
        case 0:
            network_screen();
            break;
        case 1:
            display_screen();
            break;
        case 2:
            pf_volume_step(ui_list_dir());
            volume_beep();
            break;
        case 3:
            ui_tz_step(ui_list_dir());
            break;
        case 4:
            autostart_screen();
            break;
        case 5:
            sysmon_screen();
            break;
        case 6:
            updates_screen();
            break;
        case 7: {
            char path[64];
            if (pf_app_find("selftest", path, sizeof(path)) == PF_APP_NONE) {
                const char *l[] = {"Self-test app not found", "", "Expected:", "CardputerIDE/apps/selftest.wasm"};
                message("Settings", l, 4, C_WARN);
            } else {
                run_app("selftest");
            }
            break;
        }
        case 8:
            if (confirm("Reboot", "Restart the Cardputer?", NULL)) {
                status(C_WARN, "Restarting...");
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
            break;
        case 9:
            if (confirm("Reboot to USB serial", "USB serial until the next", "restart (esptool, logs)?")) {
                status(C_WARN, "Restarting, USB serial once...");
                pf_usb_reboot_serial_once();
            }
            break;
        default:
            info_screen("About", fill_about);
            break;
        }
    }
}


/* ---------- home: icon carousel ---------- */

/* Home: WebIDE, Apps, the apps pinned from the Apps screen, Settings */
enum { H_WEBIDE, H_APPS, H_PIN, H_SETTINGS };
typedef struct {
    const uint16_t *icon;
    const char *name;
    uint8_t kind;
    int8_t pin;               /* H_PIN: index in s_pinned */
} home_item_t;

static pinned_t *s_pinned;    /* MAX_PINS, made once */
static home_item_t HOME[3 + MAX_PINS];
static int HOME_N;

static void home_build(void)
{
    if (!s_pinned) {
        s_pinned = calloc(MAX_PINS, sizeof(pinned_t));
    }
    int np = s_pinned ? pinned_load(s_pinned) : 0;
    HOME_N = 0;
    HOME[HOME_N++] = (home_item_t){icon_webui, "WebIDE", H_WEBIDE, -1};
    HOME[HOME_N++] = (home_item_t){icon_apps, "Apps", H_APPS, -1};
    for (int i = 0; i < np; i++) {
        HOME[HOME_N++] = (home_item_t){s_pinned[i].icon16, s_pinned[i].ent.title, H_PIN, (int8_t)i};
    }
    HOME[HOME_N++] = (home_item_t){icon_settings, "Settings", H_SETTINGS, -1};
}
#define BAND_Y    13         /* icon band */
#define BAND_H    76
#define LABEL_Y   90         /* big name (pf_font_l, 20 px) */
#define SUB_Y     110        /* one line of detail (pf_font_s) */
#define HINT_Y    123
#define SPACING   78.0f      /* px between icon centres */

static const uint16_t C_HOME_BG = PF_RGB(16, 18, 26);
static const uint16_t C_PLATE   = PF_RGB(232, 117, 24);

/* draw callback for pf_ui_render: background, highlight plate, icons */
static void carousel_draw(uint16_t *buf, int y0, int lines, void *ctx)
{
    float pos = *(const float *)ctx;
    for (int y = 0; y < lines; y++) {
        /* subtle vertical gradient */
        int t = (y0 + y - BAND_Y) * 6 / BAND_H;
        uint16_t c = pf_ui_px(pf_ui_blend(C_HOME_BG, PF_RGB(30, 34, 48), t < 0 ? 0 : t > 15 ? 15 : t));
        uint16_t *row = buf + y * PF_UI_W;
        for (int x = 0; x < PF_UI_W; x++) {
            row[x] = c;
        }
    }
    const int cy = BAND_Y + BAND_H / 2;
    for (int i = 0; i < HOME_N; i++) {
        float rel = (float)i - pos;
        while (rel > HOME_N / 2.0f) {
            rel -= HOME_N;
        }
        while (rel < -HOME_N / 2.0f) {
            rel += HOME_N;
        }
        float a = fabsf(rel);
        if (a > 2.2f) {
            continue;
        }
        /* 48 px in the middle, 32 px next to it, 24 px further out */
        float sizef = a < 1.0f ? 48.0f - 16.0f * a : 32.0f - 8.0f * (a - 1.0f);
        int size = (int)(sizef + 0.5f);
        int cx = (int)(PF_UI_W / 2 + rel * SPACING + 0.5f);
        int left = cx - size / 2, top = cy - size / 2;
        int dim = a < 1.0f ? (int)(a * 7.0f) : 7 + (int)((a - 1.0f) * 5.0f);   /* 0 = full colour */

        /* plate behind the selected icon, fading as it moves away */
        if (a < 0.6f) {
            int pl = 60, px0 = cx - pl / 2, py0 = cy - pl / 2;
            int alpha = (int)((0.6f - a) / 0.6f * 5.0f);   /* up to 5/15 */
            for (int y = 0; y < lines; y++) {
                int sy = y0 + y - py0;
                if (sy < 0 || sy >= pl) {
                    continue;
                }
                uint16_t *row = buf + y * PF_UI_W;
                for (int sx = 0; sx < pl; sx++) {
                    int x = px0 + sx;
                    if (x < 0 || x >= PF_UI_W) {
                        continue;
                    }
                    /* rounded corners, radius 8; 2 px outline + faint fill */
                    int dx = sx < 8 ? 8 - sx : sx > pl - 9 ? sx - (pl - 9) : 0;
                    int dy = sy < 8 ? 8 - sy : sy > pl - 9 ? sy - (pl - 9) : 0;
                    int d2 = dx * dx + dy * dy;
                    if (d2 > 64) {
                        continue;
                    }
                    bool edge = sx < 2 || sy < 2 || sx >= pl - 2 || sy >= pl - 2 || d2 > 36;
                    int al = edge ? alpha * 3 : alpha / 2;
                    uint16_t under = pf_ui_px(row[x]);   /* back to native order */
                    row[x] = pf_ui_px(pf_ui_blend(under, C_PLATE, al > 15 ? 15 : al));
                }
            }
        }
        /* icon, nearest-neighbour scaled */
        for (int y = 0; y < lines; y++) {
            int sy = y0 + y - top;
            if (sy < 0 || sy >= size) {
                continue;
            }
            const uint16_t *src = HOME[i].icon + (sy * 16 / size) * 16;
            uint16_t *row = buf + y * PF_UI_W;
            for (int sx = 0; sx < size; sx++) {
                int x = left + sx;
                if (x < 0 || x >= PF_UI_W) {
                    continue;
                }
                uint16_t c = src[sx * 16 / size];
                if (c == ICON_KEY) {
                    continue;
                }
                if (dim) {
                    c = pf_ui_blend(c, C_HOME_BG, dim > 15 ? 15 : dim);
                }
                row[x] = pf_ui_px(c);
            }
        }
    }
}

static int count_apps(void)
{
    int n = 0;
    DIR *d = opendir(PF_APP_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            size_t l = strlen(e->d_name);
            n += (l > 5 && strcasecmp(e->d_name + l - 5, ".wasm") == 0) ||
                 (l > 3 && strcasecmp(e->d_name + l - 3, ".py") == 0) ||
                 (l > 4 && strcasecmp(e->d_name + l - 4, ".elf") == 0);
        }
        closedir(d);
    }
    return n;
}

static void home_detail(int sel, char *out, size_t n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    switch (HOME[sel].kind) {
    case H_APPS: {
        int c = count_apps();
        snprintf(out, n, c == 1 ? "System apps + 1 of yours" : "System apps + %d of yours", c);
        break;
    }
    case H_WEBIDE:
        snprintf(out, n, pf_net_services_on() ? "Running" : "Open in a browser");
        break;
    case H_PIN: {
        const app_ent_t *a = &s_pinned[HOME[sel].pin].ent;
        if (a->sys >= 0) {
            snprintf(out, n, "%s", SYS_APPS[a->sys].about);
        } else {
            snprintf(out, n, "My app  %s  %uK", a->kind, a->kb);
        }
        break;
    }
    default:
        if (net.mode == PF_NET_MODE_OFF) {
            snprintf(out, n, "Network (Wi-Fi off), display, updates");
        } else if (net.state == PF_NET_CONNECTED) {
            snprintf(out, n, "Wi-Fi: %.20s", net.ssid);
        } else {
            snprintf(out, n, "Network, display, updates, about");
        }
        break;
    }
}

static void home_title(bool force)
{
    if (force) {
        pf_ui_line(ROW_TITLE, PF_ORANGE, C_BAR, " CardputerIDE");
    }
    s_icons_bg = C_BAR;
    draw_sys_icons(force);
}

static void home_text(int sel)
{
    pf_ui_text_center(LABEL_Y, &pf_font_l, PF_WHITE, C_HOME_BG, HOME[sel].name);
    char d[PF_UI_COLS + 1];
    home_detail(sel, d, sizeof(d));
    pf_ui_text_center(SUB_Y, &pf_font_s, C_DIM, C_HOME_BG, d);
}

static void home_hint(void)
{
    pf_ui_fill(0, HINT_Y, PF_UI_W, PF_UI_H - HINT_Y, C_HOME_BG);
    pf_ui_text_center(HINT_Y + 1, &pf_font_xs, PF_RGB(110, 116, 132), C_HOME_BG,
                      "Fn+[ ] volume    Opt+[ ] brightness");
}

/*
 * G0 on the home screen: a short press turns the screen off (only G0 brings it
 * back, everything keeps running); held for 1 s it puts the Cardputer into deep
 * sleep once G0 is let go (G0 also wakes it, so it must be up first).
 */
#define G0_LONG_US 1000000
static void home_g0(void)
{
    int64_t t0 = esp_timer_get_time();
    bool lng = false;
    const int x0 = 60, w = PF_UI_W - 70, y = HINT_Y + 3;
    while (pf_kbd_g0_down()) {
        int64_t held = esp_timer_get_time() - t0;
        if (!lng && held > 150000) {             /* a real hold: show the gauge */
            if (held >= G0_LONG_US) {
                lng = true;
                pf_ui_fill(0, HINT_Y, PF_UI_W, PF_UI_H - HINT_Y, C_HOME_BG);
                pf_ui_text_center(HINT_Y, &pf_font_s, C_WARN, C_HOME_BG, "Let go to sleep");
            } else {
                pf_ui_fill(0, HINT_Y, PF_UI_W, PF_UI_H - HINT_Y, C_HOME_BG);
                pf_ui_text_aa(8, HINT_Y, &pf_font_s, C_DIM, C_HOME_BG, "Sleep");
                int f = (int)(w * held / G0_LONG_US);
                pf_ui_fill(x0, y, f, 6, C_ACCENT);
                pf_ui_fill(x0 + f, y, w - f, 6, C_TILE);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    pf_kbd_flush();
    if (!lng) {
        pf_power_screen_off();
        return;
    }
    pf_ui_fill(0, HINT_Y, PF_UI_W, PF_UI_H - HINT_Y, C_HOME_BG);
    pf_ui_text_center(HINT_Y, &pf_font_s, C_DIM, C_HOME_BG, "Sleeping. G0 wakes it up");
    pf_power_sleep_now();
    vTaskDelay(portMAX_DELAY);
}

static float ease_out(float t)
{
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

/* Returns the chosen item (0..HOME_N-1). *sel keeps the position. */
static int home_screen(int *sel)
{
    float pos = (float)*sel;
    home_title(true);
    pf_ui_render(BAND_Y - 1, BAND_H + 1, carousel_draw, &pos);
    home_text(*sel);
    home_hint();
    pf_kbd_flush();
    int64_t next_refresh = esp_timer_get_time() + 1000000;
    while (1) {
        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(200))) {
            if (esp_timer_get_time() >= next_refresh) {
                home_title(false);
                char d[PF_UI_COLS + 1];
                home_detail(*sel, d, sizeof(d));
                pf_ui_text_center(SUB_Y, &pf_font_s, C_DIM, C_HOME_BG, d);
                next_refresh = esp_timer_get_time() + 1000000;
            }
            continue;
        }
        if (k.key == PF_KEY_G0) {
            home_g0();
            home_hint();
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            pf_ui_clear(C_HOME_BG);
            home_title(true);
            pf_ui_render(BAND_Y - 1, BAND_H + 1, carousel_draw, &pos);
            home_text(*sel);
            home_hint();
            continue;
        }
        int dir = 0;
        if (k.key == PF_KEY_LEFT || k.key == ',' || k_up(&k)) {
            dir = -1;
        } else if (k.key == PF_KEY_RIGHT || k.key == '/' || k_down(&k)) {
            dir = 1;
        } else if (k_enter(&k)) {
            return *sel;
        } else if (k.key >= '1' && k.key < '1' + HOME_N && k.key <= '9') {
            *sel = k.key - '1';
            return *sel;
        }
        if (!dir) {
            continue;
        }
        /* slide: ~170 ms, eased */
        float from = pos, to = pos + dir;
        int64_t t0 = esp_timer_get_time();
        const float dur = 170000.0f;
        while (1) {
            float t = (esp_timer_get_time() - t0) / dur;
            if (t > 1.0f) {
                t = 1.0f;
            }
            pos = from + (to - from) * ease_out(t);
            pf_ui_render(BAND_Y - 1, BAND_H + 1, carousel_draw, &pos);
            if (t >= 1.0f) {
                break;
            }
        }
        *sel = ((int)lroundf(to) % HOME_N + HOME_N) % HOME_N;
        pos = (float)*sel;
        home_text(*sel);
    }
}

void ui_run(const ui_ctx_t *ctx)
{
    s_ctx = ctx;
    ui_time_init();
    if (ctx->crash.crashed) {
        char l1[PF_UI_COLS + 1], l2[PF_UI_COLS + 1];
        snprintf(l1, sizeof(l1), "%.30s", pf_reset_reason_str(ctx->crash.reason));
        snprintf(l2, sizeof(l2), "at %.27s", ctx->crash.where[0] ? ctx->crash.where : "?");
        const char *l[] = {"The last run crashed:", l1, l2, "", "Details: Settings > About"};
        message("CardputerIDE", l, 5, C_ERR);
    }

    if (ctx->nvs_reset) {
        char l3[PF_UI_COLS + 1];
        snprintf(l3, sizeof(l3), "%d came back from the SD card.", ctx->nvs_restored);
        const char *l[] = {"The settings could not be read", "(another firmware's format),",
                           "so they were reset.", ctx->nvs_restored > 0 ? l3 : "No copy on the SD card.",
                           "Set the web password again."};
        message("Settings", l, 5, C_WARN);
    }
    pf_kbd_set_notice(level_notice);
    ui_sysmon_start();
    home_build();
    int sel = 0;
    if (ide_nvs_get("ide_boot", 0xff) != 0xff) {     /* rebooted to switch USB to network */
        ide_nvs_set("ide_boot", -1);
        pf_ui_clear(C_BG);
        webide_run(VIA_USB);
    } else if (ide_nvs_get("drive_boot", 0) == 1) {   /* rebooted to switch USB for the drive */
        ide_nvs_set("drive_boot", -1);
        pf_ui_clear(C_BG);
        usb_drive_screen();
    } else {
        ui_autostart_boot();
    }
    while (1) {
        home_build();                           /* pins may have changed */
        if (sel >= HOME_N) {
            sel = HOME_N - 1;
        }
        pf_ui_clear(C_HOME_BG);
        int pick = home_screen(&sel);
        pf_ui_clear(C_BG);
        switch (HOME[pick].kind) {
        case H_APPS: apps_screen(); break;
        case H_WEBIDE: webui_screen(); break;
        case H_PIN: open_entry(&s_pinned[HOME[pick].pin].ent); break;
        default: settings_screen(); break;
        }
    }
}
