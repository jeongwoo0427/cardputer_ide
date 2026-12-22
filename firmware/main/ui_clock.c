/*
 * Clock (Apps > Clock): four pages, Tab or Left / Right to switch.
 *   Clock      the time in big digits, the date, the time zone; H: 12 / 24-hour
 *   Stopwatch  Enter start / stop, Space lap, Backspace reset
 *   Timer      type the time (digits fill from the right, like a microwave), Up / Down
 *              add or take a minute, Enter start / pause, Backspace reset. It keeps
 *              counting when you leave the Clock and rings on the speaker wherever you are
 *              (not while an app runs); a key stops the ring.
 *   World      cities with daylight saving: Enter adds one, Backspace removes it
 * The stopwatch and the timer live in RAM: they keep going until a restart.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pf_board.h"
#include "pf_font.h"
#include "pf_runner.h"
#include "clock_zones.h"
#include "ui_priv.h"
#include "ui_tools.h"

#define TAB_Y     13
#define BIG_Y     32
#define BIG_H     40
#define LINE1_Y   80
#define LINE2_Y   94
#define LINE3_Y   106
#define TIME_SET  1735689600        /* 2025-01-01: before that the clock was never set */

enum { P_CLOCK, P_STOPWATCH, P_TIMER, P_WORLD, P_N };
static const char *const PAGE_NAME[P_N] = {"Clock", "Stopwatch", "Timer", "World"};
static int s_page;

/* ---------- big digits: pf_font_l at 2x (smoothly scaled), and 1x for the small part ---------- */

typedef struct {
    char big[12], small[8];
    uint16_t fg;
    uint16_t pal[16];
} bigtext_t;

static int glyph_a(char c, int x, int y)
{
    const pf_font_t *f = &pf_font_l;
    if (c < 0x20 || c > 0x7E || x < 0 || y < 0 || x >= f->w || y >= f->h) {
        return 0;
    }
    const uint8_t *g = f->data + (c - 0x20) * (f->w * f->h / 2);
    int k = y * f->w + x;
    return (g[k / 2] >> ((k & 1) ? 0 : 4)) & 15;
}

/* alpha of char c at 2x, pixel (px, py) of its 24 x 40 cell: bilinear */
static int glyph_a2(char c, int px, int py)
{
    int sx = px * 8 - 4, sy = py * 8 - 4;          /* source position * 16 */
    int x0 = sx >> 4, y0 = sy >> 4, fx = sx & 15, fy = sy & 15;
    if (sx < 0) {
        x0 = 0, fx = 0;
    }
    if (sy < 0) {
        y0 = 0, fy = 0;
    }
    int a = glyph_a(c, x0, y0) * (16 - fx) + glyph_a(c, x0 + 1, y0) * fx;
    int b = glyph_a(c, x0, y0 + 1) * (16 - fx) + glyph_a(c, x0 + 1, y0 + 1) * fx;
    return (a * (16 - fy) + b * fy) / 256;
}

static void big_cb(uint16_t *buf, int y0, int lines, void *ctx)
{
    const bigtext_t *t = ctx;
    int nb = strlen(t->big), ns = strlen(t->small);
    int w = nb * 24 + (ns ? 2 + ns * 12 : 0);
    int x0 = (PF_UI_W - w) / 2;
    for (int l = 0; l < lines; l++) {
        int y = y0 + l - BIG_Y;
        uint16_t *row = buf + l * PF_UI_W;
        for (int x = 0; x < PF_UI_W; x++) {
            int a = 0, dx = x - x0;
            if (dx >= 0 && dx < nb * 24) {
                a = glyph_a2(t->big[dx / 24], dx % 24, y);
            } else if (ns && dx >= nb * 24 + 2 && dx < w) {
                int sx = dx - nb * 24 - 2;
                a = glyph_a(t->small[sx / 12], sx % 12, y - 15);   /* baselines line up */
            }
            row[x] = t->pal[a];
        }
    }
}

static void big_draw(const char *big, const char *small, uint16_t fg)
{
    static bigtext_t last;
    bigtext_t t = {.fg = fg};
    snprintf(t.big, sizeof(t.big), "%s", big);
    snprintf(t.small, sizeof(t.small), "%s", small);
    if (!strcmp(t.big, last.big) && !strcmp(t.small, last.small) && fg == last.fg) {
        return;
    }
    for (int i = 0; i < 16; i++) {
        t.pal[i] = pf_ui_px(pf_ui_blend(C_BG, fg, i));
    }
    pf_ui_render(BIG_Y, BIG_H, big_cb, &t);
    last = t;
}

static void big_reset(void)
{
    big_draw("", "", C_BG);         /* the next big_draw always draws */
}

static void text_line(int y, uint16_t color, const char *s)
{
    pf_ui_text_center(y, &pf_font_s, color, C_BG, s);
}

static void tabs_draw(void)
{
    int x = 4;
    pf_ui_fill(0, TAB_Y, PF_UI_W, 14, C_BG);
    for (int i = 0; i < P_N; i++) {
        int w = strlen(PAGE_NAME[i]) * pf_font_s.w;
        pf_ui_text_aa(x, TAB_Y, &pf_font_s, i == s_page ? C_ACCENT : C_DIM, C_BG, PAGE_NAME[i]);
        if (i == s_page) {
            pf_ui_fill(x, TAB_Y + 12, w, 1, C_ACCENT);
        }
        x += w + 14;
    }
}

static void body_clear(void)
{
    pf_ui_fill(0, TAB_Y + 14, PF_UI_W, PF_UI_ROWS * PF_UI_ROW_H - TAB_Y - 14, C_BG);
    big_reset();
}

/* ---------- settings ---------- */

static bool s_12h;
static char s_world[96];

static void settings_load(void)
{
    nvs_handle_t h;
    uint8_t v = 0;
    size_t n = sizeof(s_world);
    strlcpy(s_world, "London,New York,Tokyo,Sydney", sizeof(s_world));
    if (nvs_open("cide", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "clock12", &v);
        if (nvs_get_str(h, "world", s_world, &n) != ESP_OK) {
            strlcpy(s_world, "London,New York,Tokyo,Sydney", sizeof(s_world));
        }
        nvs_close(h);
    }
    s_12h = v;
}

static void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "clock12", s_12h);
        nvs_set_str(h, "world", s_world);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---------- Clock ---------- */

static void clock_page(bool full)
{
    time_t now = time(NULL);
    if (now < TIME_SET) {
        big_draw("--:--", "", C_DIM);
        if (full) {
            text_line(LINE1_Y, C_DIM, "The clock is not set yet");
            text_line(LINE2_Y, C_DIM, "Join Wi-Fi: Settings > Network");
        }
        return;
    }
    struct tm t;
    localtime_r(&now, &t);
    char big[8], small[8], date[40], zone[16], line[40];
    int h = t.tm_hour;
    if (s_12h) {
        h = h % 12 ? h % 12 : 12;
        snprintf(big, sizeof(big), "%d:%02d", h, t.tm_min);
        snprintf(small, sizeof(small), "%02d%s", t.tm_sec, t.tm_hour < 12 ? "am" : "pm");
    } else {
        snprintf(big, sizeof(big), "%02d:%02d", h, t.tm_min);
        snprintf(small, sizeof(small), "%02d", t.tm_sec);
    }
    big_draw(big, small, C_FG);
    strftime(date, sizeof(date), "%A %d %B %Y", &t);
    text_line(LINE1_Y, C_FG, date);
    ui_tz_name(zone, sizeof(zone));
    snprintf(line, sizeof(line), "%s   %s", zone, s_12h ? "12-hour" : "24-hour");
    text_line(LINE2_Y, C_DIM, line);
}

/* ---------- Stopwatch ---------- */

#define MAX_LAPS 99
static struct {
    bool run;
    int64_t start_us, acc_us;
    int64_t laps[MAX_LAPS];         /* total time at each lap */
    int nlaps;
} SW;

static int64_t sw_now(void)
{
    return SW.acc_us + (SW.run ? esp_timer_get_time() - SW.start_us : 0);
}

static void fmt_span(int64_t us, char *big, size_t nb, char *small, size_t ns, bool centis)
{
    int64_t cs = us / 10000;
    int h = cs / 360000, m = cs / 6000 % 60, s = cs / 100 % 60, c = cs % 100;
    if (h) {
        snprintf(big, nb, "%d:%02d:%02d", h, m, s);
        snprintf(small, ns, "%s", "");
    } else {
        snprintf(big, nb, "%02d:%02d", m, s);
        snprintf(small, ns, centis ? ".%02d" : "", c);
    }
}

static void sw_page(bool full)
{
    char big[12], small[8];
    fmt_span(sw_now(), big, sizeof(big), small, sizeof(small), true);
    big_draw(big, small, SW.run ? C_FG : C_DIM);
    if (!full) {
        return;
    }
    if (!SW.nlaps) {
        text_line(LINE1_Y, C_DIM, SW.run ? "running" : sw_now() ? "stopped" : "");
    } else {
        text_line(LINE1_Y, C_DIM, "lap      split    total");
    }
    for (int i = 0; i < 2; i++) {
        int k = SW.nlaps - 1 - i;
        char line[40] = "";
        if (k >= 0) {
            char a[12], as[8], b[12], bs[8];
            int64_t split = SW.laps[k] - (k ? SW.laps[k - 1] : 0);
            fmt_span(split, a, sizeof(a), as, sizeof(as), true);
            fmt_span(SW.laps[k], b, sizeof(b), bs, sizeof(bs), true);
            snprintf(line, sizeof(line), "%3d   %s%s  %s%s", k + 1, a, as, b, bs);
        }
        text_line(i ? LINE3_Y : LINE2_Y, i ? C_DIM : C_FG, line);
    }
}

static void sw_key(const pf_key_t *k, bool *full)
{
    if (k->key == PF_KEY_ENTER) {
        if (SW.run) {
            SW.acc_us += esp_timer_get_time() - SW.start_us;
        } else {
            SW.start_us = esp_timer_get_time();
        }
        SW.run = !SW.run;
        *full = true;
    } else if (k->key == ' ' && SW.run && SW.nlaps < MAX_LAPS) {
        SW.laps[SW.nlaps++] = sw_now();
        *full = true;
    } else if (k->key == PF_KEY_BACKSPACE && !SW.run) {
        memset(&SW, 0, sizeof(SW));
        *full = true;
    }
}

/* ---------- Timer ---------- */

enum { TM_IDLE, TM_RUN, TM_PAUSE, TM_DONE };
static struct {
    int state;
    char digits[7];             /* typed, right-aligned "HHMMSS" without the leading zeros */
    int64_t set_ms;             /* the length it was started with */
    int64_t end_us, left_ms;
    int64_t done_us;
    uint32_t gen;               /* a running ring task stops when this changes */
    volatile bool ringing, ring_stop;
} TM;

static int64_t digits_ms(void)
{
    char d[7];
    snprintf(d, sizeof(d), "%06d", atoi(TM.digits));
    int h = (d[0] - '0') * 10 + d[1] - '0', m = (d[2] - '0') * 10 + d[3] - '0', s = (d[4] - '0') * 10 + d[5] - '0';
    return ((int64_t)h * 3600 + m * 60 + s) * 1000;
}

static void tm_set(int state)
{
    bool was = TM.state == TM_RUN, is = state == TM_RUN;
    TM.state = state;
    TM.gen++;
    if (was != is) {
        pf_power_hold(is);       /* no deep sleep while it counts */
    }
}

static void ring(void)
{
    pf_power_wake();
    pf_runner_status_t st;
    pf_runner_get_status(&st);
    if (st.state == PF_RUN_RUNNING) {
        return;                  /* the app may be using the speaker */
    }
    tools_audio_t au;
    if (!tools_audio_open(&au, true, 16000, NULL)) {
        return;
    }
    tools_audio_volume(&au, 70);
    TM.ringing = true;
    TM.ring_stop = false;
    int64_t t0 = esp_timer_get_time(), act = pf_power_last_activity_us();
    while (!TM.ring_stop && pf_power_last_activity_us() == act && esp_timer_get_time() - t0 < 30000000) {
        for (int i = 0; i < 3 && !TM.ring_stop; i++) {
            tools_audio_tone(&au, 1760, 90, 12000);
            tools_audio_tone(&au, 1760, 70, 0);
        }
        tools_audio_tone(&au, 1760, 500, 0);
    }
    tools_audio_close(&au);
    TM.ringing = false;
}

static void timer_task(void *arg)
{
    uint32_t gen = (uint32_t)(uintptr_t)arg;
    while (TM.gen == gen && TM.state == TM_RUN) {
        int64_t left = TM.end_us - esp_timer_get_time();
        if (left <= 0) {
            TM.done_us = esp_timer_get_time();
            tm_set(TM_DONE);
            ring();
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(left > 200000 ? 200 : left / 1000 + 1));
    }
    vTaskDelete(NULL);
}

static void tm_start(int64_t ms)
{
    TM.end_us = esp_timer_get_time() + ms * 1000;
    tm_set(TM_RUN);
    if (xTaskCreate(timer_task, "clock_timer", 4096, (void *)(uintptr_t)TM.gen, 4, NULL) != pdPASS) {
        tm_set(TM_PAUSE);
        TM.left_ms = ms;
    }
}

static void tm_page(void)
{
    int64_t ms = TM.state == TM_RUN ? (TM.end_us - esp_timer_get_time() + 999) / 1000
                 : TM.state == TM_PAUSE ? TM.left_ms
                 : TM.state == TM_DONE ? 0 : digits_ms();
    if (ms < 0) {
        ms = 0;
    }
    if (TM.state == TM_RUN) {
        ms = (ms + 999) / 1000 * 1000;     /* a countdown shows the second it is in */
    }
    char big[12], small[8];
    fmt_span(ms * 1000, big, sizeof(big), small, sizeof(small), false);
    bool blink = TM.state == TM_DONE && (esp_timer_get_time() / 500000) % 2;
    big_draw(big, small, TM.state == TM_DONE ? (blink ? C_ACCENT : C_ERR) : TM.state == TM_RUN ? C_FG : C_DIM);
    char line[40] = "";
    uint16_t color = C_DIM;
    switch (TM.state) {
    case TM_IDLE:
        snprintf(line, sizeof(line), "%s", TM.digits[0] ? "Enter starts" : "Type a time: 500 = 5:00");
        break;
    case TM_RUN: {
        time_t end = time(NULL) + ms / 1000;
        struct tm t;
        localtime_r(&end, &t);
        if (time(NULL) >= TIME_SET) {
            strftime(line, sizeof(line), s_12h ? "rings at %I:%M:%S %p" : "rings at %H:%M:%S", &t);
        } else {
            snprintf(line, sizeof(line), "running");
        }
        break;
    }
    case TM_PAUSE:
        snprintf(line, sizeof(line), "paused");
        break;
    case TM_DONE: {
        int ago = (esp_timer_get_time() - TM.done_us) / 60000000;
        if (ago) {
            snprintf(line, sizeof(line), "Time's up (%d min ago)", ago);
        } else {
            snprintf(line, sizeof(line), "Time's up!");
        }
        color = C_ACCENT;
        break;
    }
    }
    text_line(LINE1_Y, color, line);
    /* progress */
    int bw = 200, bx = 20, by = LINE2_Y + 4;
    if (TM.state == TM_RUN || TM.state == TM_PAUSE) {
        int done = TM.set_ms ? (int)((TM.set_ms - ms) * bw / TM.set_ms) : 0;
        done = done < 0 ? 0 : done > bw ? bw : done;
        pf_ui_fill(bx, by, done, 3, C_ACCENT);
        pf_ui_fill(bx + done, by, bw - done, 3, C_SEL_BG);
    } else {
        pf_ui_fill(bx, by, bw, 3, C_BG);
    }
}

static void tm_key(const pf_key_t *k, bool *full)
{
    if (TM.ringing) {
        TM.ring_stop = true;     /* the first key only stops the ring */
        return;
    }
    *full = true;
    if (k->key == PF_KEY_ENTER) {
        if (TM.state == TM_IDLE || TM.state == TM_DONE) {
            int64_t ms = TM.state == TM_DONE ? TM.set_ms : digits_ms();
            if (ms > 0) {
                TM.set_ms = ms;
                tm_start(ms);
            }
        } else if (TM.state == TM_RUN) {
            TM.left_ms = (TM.end_us - esp_timer_get_time()) / 1000;
            tm_set(TM_PAUSE);
        } else {
            tm_start(TM.left_ms);
        }
    } else if (k->key == PF_KEY_BACKSPACE || k->key == PF_KEY_DELETE) {
        if (TM.state == TM_IDLE) {
            int n = strlen(TM.digits);
            if (n) {
                TM.digits[n - 1] = 0;
            }
        } else {
            tm_set(TM_IDLE);     /* back to the time it was set to */
        }
    } else if (TM.state == TM_IDLE && k->key >= '0' && k->key <= '9') {
        int n = strlen(TM.digits);
        if (n < 6 && !(n == 0 && k->key == '0')) {
            TM.digits[n] = (char)k->key;
            TM.digits[n + 1] = 0;
        }
    } else if (TM.state == TM_IDLE && (k->key == PF_KEY_UP || k->key == PF_KEY_DOWN)) {
        int64_t ms = digits_ms() + (k->key == PF_KEY_UP ? 60000 : -60000);
        ms = ms < 0 ? 0 : ms > (99 * 3600 + 59 * 60 + 59) * 1000LL ? (99 * 3600 + 59 * 60 + 59) * 1000LL : ms;
        int s = ms / 1000;
        snprintf(TM.digits, sizeof(TM.digits), "%d", (s / 3600) * 10000 + (s / 60 % 60) * 100 + s % 60);
        if (!strcmp(TM.digits, "0")) {
            TM.digits[0] = 0;
        }
    } else {
        *full = false;
    }
}

/* ---------- World ---------- */

#define MAX_WORLD 6
static int s_wsel;

static int world_list(const clock_city_t *out[MAX_WORLD])
{
    int n = 0;
    char tmp[sizeof(s_world)];
    strlcpy(tmp, s_world, sizeof(tmp));
    for (char *save, *tok = strtok_r(tmp, ",", &save); tok && n < MAX_WORLD; tok = strtok_r(NULL, ",", &save)) {
        for (int i = 0; i < CLOCK_NCITIES; i++) {
            if (!strcmp(CLOCK_CITIES[i].name, tok)) {
                out[n++] = &CLOCK_CITIES[i];
            }
        }
    }
    return n;
}

static void world_save(const clock_city_t *c[], int n)
{
    s_world[0] = 0;
    for (int i = 0; i < n; i++) {
        strlcat(s_world, i ? "," : "", sizeof(s_world));
        strlcat(s_world, c[i]->name, sizeof(s_world));
    }
    settings_save();
}

static void world_page(bool full)
{
    const clock_city_t *c[MAX_WORLD];
    int n = world_list(c);
    time_t now = time(NULL);
    struct tm here;
    localtime_r(&now, &here);
    if (s_wsel >= n) {
        s_wsel = n ? n - 1 : 0;
    }
    for (int i = 0; i < MAX_WORLD; i++) {
        int y = TAB_Y + 18 + i * 13;
        char line[40] = "";
        bool sel = i == s_wsel && i < n;
        if (i < n) {
            int off = clock_city_offset(c[i], now);
            time_t lt = now + off * 60;
            struct tm t;
            gmtime_r(&lt, &t);
            char tm_s[12], diff[8], day[4];
            int h = t.tm_hour;
            if (s_12h) {
                snprintf(tm_s, sizeof(tm_s), "%2d:%02d%s", h % 12 ? h % 12 : 12, t.tm_min, h < 12 ? "a" : "p");
            } else {
                snprintf(tm_s, sizeof(tm_s), "%02d:%02d", h, t.tm_min);
            }
            int d = off - ui_tz_min(), ad = abs(d);
            if (d == 0) {
                snprintf(diff, sizeof(diff), "same");
            } else if (ad % 60) {
                snprintf(diff, sizeof(diff), "%c%d:%02d", d < 0 ? '-' : '+', ad / 60, ad % 60);
            } else {
                snprintf(diff, sizeof(diff), "%c%dh", d < 0 ? '-' : '+', ad / 60);
            }
            strftime(day, sizeof(day), "%a", &t);
            if (now < TIME_SET) {
                snprintf(line, sizeof(line), " %-11.11s     --:--  %5s", c[i]->name, diff);
            } else {
                snprintf(line, sizeof(line), " %-11.11s %s %6s %5s", c[i]->name, day, tm_s, diff);
            }
        } else if (i == n && n < MAX_WORLD) {
            snprintf(line, sizeof(line), " %s", n ? "" : "No cities: Enter adds one");
        }
        uint16_t bg = sel ? C_SEL_BG : C_BG;
        pf_ui_fill(0, y, PF_UI_W, 13, bg);
        pf_ui_text_aa(0, y, &pf_font_s, i < n ? C_FG : C_DIM, bg, line);
    }
    (void)full;
}

static void world_key(const pf_key_t *k, bool *full)
{
    const clock_city_t *c[MAX_WORLD];
    int n = world_list(c);
    if (k->key == PF_KEY_UP && s_wsel > 0) {
        s_wsel--;
    } else if (k->key == PF_KEY_DOWN && s_wsel < n - 1) {
        s_wsel++;
    } else if ((k->key == PF_KEY_BACKSPACE || k->key == PF_KEY_DELETE) && n) {
        memmove(&c[s_wsel], &c[s_wsel + 1], sizeof(c[0]) * (n - s_wsel - 1));
        world_save(c, n - 1);
    } else if (k->key == PF_KEY_ENTER) {
        if (n >= MAX_WORLD) {
            const char *l[] = {"Up to 6 cities", "", "Backspace removes one"};
            message("World", l, 3, C_WARN);
        } else {
            static const char *items[64];
            for (int i = 0; i < CLOCK_NCITIES && i < 64; i++) {
                items[i] = CLOCK_CITIES[i].name;
            }
            static int pick = 0;
            int r = list_menu("Add a city", items, CLOCK_NCITIES, &pick, " Enter: add   Esc: back", NULL);
            if (r >= 0) {
                c[n] = &CLOCK_CITIES[r];
                world_save(c, n + 1);
                s_wsel = n;
            }
        }
        title("Clock");
        tabs_draw();
        body_clear();
    } else {
        return;
    }
    *full = true;
}

/* ---------- the screen ---------- */

static void hint_for_page(void)
{
    static const char *const H[P_N] = {
        " Tab: next page   H: 12/24h",
        " Enter start/stop  Space lap",
        " Enter start/pause  Bksp reset",
        " Enter: add  Bksp: remove",
    };
    hint(H[s_page]);
}

void clock_screen(void)
{
    settings_load();
    title("Clock");
    tabs_draw();
    body_clear();
    hint_for_page();
    pf_kbd_flush();
    bool full = true;
    int last_sec = -1;
    while (1) {
        int64_t now = esp_timer_get_time();
        int sec = now / 1000000;
        bool fast = (s_page == P_STOPWATCH && SW.run) || (s_page == P_TIMER && TM.state == TM_DONE);
        if (full || fast || sec != last_sec || s_page == P_TIMER) {
            switch (s_page) {
            case P_CLOCK:     clock_page(full); break;
            case P_STOPWATCH: sw_page(full); break;
            case P_TIMER:     tm_page(); break;
            case P_WORLD:     if (full || sec != last_sec) world_page(full); break;
            }
            if (sec != last_sec) {
                draw_sys_icons(false);
            }
            last_sec = sec;
            full = false;
        }
        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(fast ? 40 : 100))) {
            continue;
        }
        if (TM.ringing) {
            TM.ring_stop = true;          /* any key stops the ring */
            continue;
        }
        if (k.key == PF_KEY_REDRAW) {
            title("Clock");
            tabs_draw();
            body_clear();
            hint_for_page();
            full = true;
            continue;
        }
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0 || k.key == '`') {
            break;
        }
        if (k.key == PF_KEY_TAB || k.key == PF_KEY_LEFT || k.key == PF_KEY_RIGHT) {
            int d = k.key == PF_KEY_LEFT || (k.key == PF_KEY_TAB && (k.mods & PF_MOD_SHIFT)) ? -1 : 1;
            s_page = ui_wrap(s_page, d, P_N);
            tabs_draw();
            body_clear();
            hint_for_page();
            full = true;
            continue;
        }
        switch (s_page) {
        case P_CLOCK:
            if (k.key == 'h' || k.key == 'H') {
                s_12h = !s_12h;
                settings_save();
                full = true;
            }
            break;
        case P_STOPWATCH: sw_key(&k, &full); break;
        case P_TIMER:     tm_key(&k, &full); break;
        case P_WORLD:     world_key(&k, &full); break;
        }
        if (full) {
            body_clear();
        }
    }
    pf_kbd_flush();
}
