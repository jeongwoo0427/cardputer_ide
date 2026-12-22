/*
 * Python: an interactive MicroPython prompt on the Cardputer (Apps > Python), and the
 * same terminal while the WebIDE's PYTHON panel drives the REPL (webide_run).
 *
 *   rows      a 40 x 12 terminal in the small font; the last line is the prompt
 *   Enter     run the line (a block continues with "... "; an empty line ends it)
 *   Tab       complete a name (an empty line: indent 4 spaces)
 *   Up/Down   history (kept on the SD card)       Left/Right  move in the line
 *   Ctrl+Up/Down  scroll back                     Ctrl+L  clear the screen
 *   Ctrl+C    interrupt the running code / drop the line
 *   Esc, G0   interrupt the running code; at the prompt, leave
 *
 * The REPL runs in the app runner (pf_python_repl); its transcript comes back through the
 * log ring like any app's output, so the browser and this screen show the same thing.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "pf_appapi.h"
#include "pf_font.h"
#include "pf_log.h"
#include "pf_python.h"
#include "pf_runner.h"
#include "ui_priv.h"

#define T_COLS   40
#define T_ROWS   12
#define T_Y0     14                 /* below the title bar */
#define T_LH     10                 /* pf_font_xs */
#define SCROLLBACK 96
#define IN_MAX   200
#define RAW_MAX  256
#define HIST_N   40
#define HIST_DIR  "/sdcard/CardputerIDE/python"
#define HIST_PATH HIST_DIR "/history.txt"

enum { LC_OUT, LC_CODE, LC_ERR, LC_DIM };
static const uint16_t LC_COLOR[] = {C_OK, C_FG, C_ERR, C_DIM};

typedef struct {
    char t[T_COLS + 1];
    uint8_t color;
    uint8_t prompt;                 /* the first `prompt` chars are a ">>> " prompt */
} trow_t;

typedef struct {
    trow_t rows[SCROLLBACK];        /* finished output, wrapped; ring */
    int head, count;
    char raw[RAW_MAX + 1];          /* the line arriving from the log */
    int raw_len, esc;
    bool in_tb;                     /* inside a traceback */
    bool banner;                    /* the REPL's first lines */
    char in[IN_MAX + 1];            /* what is being typed */
    int in_len, cur;
    char hist[HIST_N][IN_MAX + 1];
    int hist_n, hist_pos;
    int scroll;                     /* rows scrolled back */
    trow_t shown[T_ROWS];           /* what is on the screen */
    int8_t shown_col[T_ROWS];       /* cursor column drawn in that row, -1 none */
    bool dirty;
} term_t;

static term_t *T;

/* ---------- scrollback ---------- */

static void push_row(const char *t, int n, int color, int prompt)
{
    trow_t *r = &T->rows[(T->head + T->count) % SCROLLBACK];
    memset(r, 0, sizeof(*r));
    if (T->count == SCROLLBACK) {
        T->head = (T->head + 1) % SCROLLBACK;
    } else {
        T->count++;
    }
    snprintf(r->t, sizeof(r->t), "%.*s", n, t);
    r->color = color;
    r->prompt = prompt;
    T->dirty = true;
}

static void push_wrapped(const char *t, int color, int prompt)
{
    int n = strlen(t);
    do {
        int k = n > T_COLS ? T_COLS : n;
        push_row(t, k, color, prompt > k ? k : prompt);
        t += k;
        n -= k;
        prompt = 0;
    } while (n > 0);
}

/* a system log line (another task's ESP_LOGx) or the runner's header: not REPL output */
static bool skip_line(const char *s)
{
    if (!strncmp(s, "=== run #", 9)) {
        return true;
    }
    return strchr("IWEDV", s[0]) && s[0] && s[1] == ' ' && s[2] == '(' && isdigit((unsigned char)s[3]);
}

static void finish_line(void)
{
    char *s = T->raw;
    s[T->raw_len] = 0;
    T->raw_len = 0;
    if (skip_line(s)) {
        return;
    }
    if (!strncmp(s, ">>> ", 4) || !strncmp(s, "... ", 4)) {
        T->banner = T->in_tb = false;
        push_wrapped(s, LC_CODE, 4);
        return;
    }
    if (!strncmp(s, "Traceback (most recent call last)", 33)) {
        T->in_tb = true;
    }
    int color = T->banner ? LC_DIM : LC_OUT;
    if (T->in_tb) {
        color = LC_ERR;
        if (s[0] != ' ' && strncmp(s, "Traceback", 9)) {
            T->in_tb = false;           /* "NameError: ..." ends it */
        }
    }
    push_wrapped(s, color, 0);
}

static void feed(const char *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (T->esc) {                   /* ANSI colour codes: ESC [ ... letter */
            if (isalpha((unsigned char)c)) {
                T->esc = 0;
            }
            continue;
        }
        if (c == 0x1b) {
            T->esc = 1;
        } else if (c == '\n') {
            finish_line();
        } else if (c == '\t') {
            for (int k = 0; k < 4 && T->raw_len < RAW_MAX; k++) {
                T->raw[T->raw_len++] = ' ';
            }
        } else if (c >= 0x20 && c < 0x7F && T->raw_len < RAW_MAX) {
            T->raw[T->raw_len++] = c;
        }
    }
    T->dirty = true;
}

/* ---------- history ---------- */

static void hist_load(void)
{
    FILE *f = fopen(HIST_PATH, "r");
    if (!f) {
        return;
    }
    char line[IN_MAX + 2];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) {
            continue;
        }
        if (T->hist_n == HIST_N) {
            memmove(T->hist[0], T->hist[1], sizeof(T->hist[0]) * (HIST_N - 1));
            T->hist_n--;
        }
        strlcpy(T->hist[T->hist_n++], line, sizeof(T->hist[0]));
    }
    fclose(f);
}

static void hist_add(const char *s)
{
    if (!s[0] || (T->hist_n && !strcmp(T->hist[T->hist_n - 1], s))) {
        return;
    }
    if (T->hist_n == HIST_N) {
        memmove(T->hist[0], T->hist[1], sizeof(T->hist[0]) * (HIST_N - 1));
        T->hist_n--;
    }
    strlcpy(T->hist[T->hist_n++], s, sizeof(T->hist[0]));
    mkdir("/sdcard/CardputerIDE", 0775);
    mkdir(HIST_DIR, 0775);
    FILE *f = fopen(HIST_PATH, "w");
    if (f) {
        for (int i = 0; i < T->hist_n; i++) {
            fprintf(f, "%s\n", T->hist[i]);
        }
        fclose(f);
    }
}

/* ---------- drawing ---------- */

static void draw_row(int r, const trow_t *row, int cur_col)
{
    int y = T_Y0 + r * T_LH;
    int n = strlen(row->t);
    char seg[T_COLS + 1];
    int x = 0;
    if (row->prompt) {
        snprintf(seg, sizeof(seg), "%.*s", row->prompt, row->t);
        pf_ui_text_aa(0, y, &pf_font_xs, C_ACCENT, C_BG, seg);
        x = row->prompt;
    }
    if (n > x) {
        snprintf(seg, sizeof(seg), "%s", row->t + x);
        pf_ui_text_aa(x * pf_font_xs.w, y, &pf_font_xs, LC_COLOR[row->color], C_BG, seg);
    }
    pf_ui_fill(n * pf_font_xs.w, y, PF_UI_W - n * pf_font_xs.w, T_LH, C_BG);
    if (cur_col >= 0 && cur_col < T_COLS) {
        char ch[2] = {cur_col < n ? row->t[cur_col] : ' ', 0};
        pf_ui_text_aa(cur_col * pf_font_xs.w, y, &pf_font_xs, C_BG, C_ACCENT, ch);
    }
}

/* the live part: the line arriving from the log, plus the input when the REPL waits */
static int live_rows(trow_t *out, int max, bool with_input, int *cur_row, int *cur_col)
{
    char buf[RAW_MAX + IN_MAX + 2];
    int plen = T->raw_len;
    memcpy(buf, T->raw, plen);
    int len = plen;
    if (with_input) {
        memcpy(buf + len, T->in, T->in_len);
        len += T->in_len;
    }
    buf[len] = 0;
    bool prompt = with_input && plen == 4 && (!strncmp(buf, ">>> ", 4) || !strncmp(buf, "... ", 4));
    int n = 0;
    *cur_row = -1;
    for (int o = 0; (o < len || o == 0) && n < max; o += T_COLS) {
        int k = len - o > T_COLS ? T_COLS : len - o;
        snprintf(out[n].t, sizeof(out[n].t), "%.*s", k, buf + o);
        out[n].color = prompt ? LC_CODE : T->in_tb ? LC_ERR : T->banner ? LC_DIM : LC_OUT;
        out[n].prompt = prompt && o == 0 ? 4 : 0;
        n++;
    }
    if (with_input) {
        int c = plen + T->cur;
        if (c / T_COLS >= n && n < max) {      /* cursor just past a full row */
            out[n].t[0] = 0;
            out[n].color = LC_CODE;
            out[n].prompt = 0;
            n++;
        }
        *cur_row = c / T_COLS;
        *cur_col = c % T_COLS;
    }
    return n;
}

static void term_draw(bool force, bool with_input)
{
    trow_t live[8] = {0};
    int cr, cc = -1;
    int nl = live_rows(live, 8, with_input, &cr, &cc);
    int total = T->count + nl;
    int max_scroll = total > T_ROWS ? total - T_ROWS : 0;
    if (T->scroll > max_scroll) {
        T->scroll = max_scroll;
    }
    int first = total - T_ROWS - T->scroll;     /* index of the top row on screen */
    if (first < 0) {
        first = 0;                              /* not full yet: from the top */
    }
    for (int r = 0; r < T_ROWS; r++) {
        int i = first + r;
        trow_t row = {.t = "", .color = LC_OUT};
        int cur = -1;
        if (i >= 0 && i < T->count) {
            row = T->rows[(T->head + i) % SCROLLBACK];
        } else if (i >= T->count && i < total) {
            row = live[i - T->count];
            if (cr == i - T->count) {
                cur = cc;
            }
        }
        if (force || memcmp(&row, &T->shown[r], sizeof(row)) || cur != T->shown_col[r]) {
            draw_row(r, &row, cur);
            T->shown[r] = row;
            T->shown_col[r] = cur;
        }
    }
    if (force) {
        pf_ui_fill(0, PF_UI_ROW_H, PF_UI_W, T_Y0 - PF_UI_ROW_H, C_BG);
        pf_ui_fill(0, T_Y0 + T_ROWS * T_LH, PF_UI_W, PF_UI_H - T_Y0 - T_ROWS * T_LH, C_BG);
    }
    T->dirty = false;
}

static void term_title(const char *ttl, bool busy)
{
    char t[24];
    snprintf(t, sizeof(t), "%s%s", ttl, busy ? ": running" : "");
    title(t);
}

/* ---------- input ---------- */

static void in_set(const char *s)
{
    strlcpy(T->in, s, sizeof(T->in));
    T->in_len = strlen(T->in);
    T->cur = T->in_len;
}

static void in_insert(const char *s, int n)
{
    if (T->in_len + n > IN_MAX) {
        n = IN_MAX - T->in_len;
    }
    if (n <= 0) {
        return;
    }
    memmove(T->in + T->cur + n, T->in + T->cur, T->in_len - T->cur + 1);
    memcpy(T->in + T->cur, s, n);
    T->in_len += n;
    T->cur += n;
}

/* the indentation for the next "... " line: the last line's, one level more after ':' */
static void auto_indent(const char *last)
{
    int ind = 0;
    while (last[ind] == ' ') {
        ind++;
    }
    int n = strlen(last);
    while (n && last[n - 1] == ' ') {
        n--;
    }
    if (n && last[n - 1] == ':') {
        ind += 4;
    }
    if (n == 0) {
        ind = 0;
    }
    char sp[IN_MAX + 1];
    memset(sp, ' ', ind);
    sp[ind] = 0;
    in_set(sp);
}

static void complete(void)
{
    char before[IN_MAX + 1];
    snprintf(before, sizeof(before), "%.*s", T->cur, T->in);
    bool blank = true;
    for (char *p = before; *p; p++) {
        blank = blank && *p == ' ';
    }
    if (blank) {
        in_insert("    ", 4 - T->cur % 4);
        return;
    }
    char out[384];
    if (!pf_python_repl_complete(before, out, sizeof(out))) {
        return;
    }
    char *list = strchr(out, '\n');
    if (list) {
        *list++ = 0;
    }
    in_insert(out, strlen(out));
    if (list && *list) {
        push_wrapped(list, LC_DIM, 0);      /* the candidates, above the prompt */
    }
}

/* ---------- the screen ---------- */

static bool wait_repl_started(uint32_t id)
{
    for (int i = 0; i < 100 && !pf_python_repl_active(); i++) {
        pf_runner_status_t st;
        pf_runner_get_status(&st);
        if (st.done_id >= id) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return pf_python_repl_active();
}

/* Runs until the REPL ends. own: this screen started it (Esc at the prompt stops it). */
static void python_term(const char *ttl, bool own, uint32_t since, uint32_t id)
{
    T->banner = true;
    memset(T->shown_col, -1, sizeof(T->shown_col));
    hist_load();
    T->hist_pos = T->hist_n;
    bool busy = false, hold = false, stopping = false;
    term_title(ttl, false);
    term_draw(true, false);
    pf_kbd_flush();
    int64_t stop_deadline = 0;
    char last_line[IN_MAX + 1] = "";

    while (1) {
        char buf[256];
        uint32_t next;
        size_t n;
        while ((n = pf_log_read(since, buf, sizeof(buf), &next)) > 0) {
            feed(buf, n);
            since = next;
        }
        pf_runner_status_t st;
        pf_runner_get_status(&st);
        if (st.done_id >= id) {
            break;
        }
        bool idle = pf_python_repl_idle();
        if (idle && pf_python_repl_take_drew()) {
            hold = true;                    /* leave the drawing up until a key */
        }
        bool drawing = hold || (!idle && pf_appapi_display_owned());
        if (busy != !idle) {
            busy = !idle;
            if (!drawing) {
                term_title(ttl, busy);
            }
        }
        if (!drawing && T->dirty) {
            term_draw(false, idle);
        }
        if (stop_deadline && esp_timer_get_time() > stop_deadline) {
            pf_ui_text_aa(0, T_Y0, &pf_font_xs, C_ERR, C_BG, "the REPL does not stop: restarting");
            vTaskDelay(pdMS_TO_TICKS(800));
            esp_restart();
        }

        pf_key_t k;
        if (!pf_kbd_get_any(&k, pdMS_TO_TICKS(30))) {
            if (!drawing) {
                draw_sys_icons(false);
            }
            continue;
        }
        if (k.key == PF_KEY_REDRAW || hold) {
            hold = false;
            term_title(ttl, busy);
            term_draw(true, idle);
            continue;
        }
        bool ctrl = k.mods & PF_MOD_CTRL;
        if ((ctrl && (k.key == 'c' || k.key == 'C')) ||
            (!idle && (k.key == PF_KEY_ESC || k.key == PF_KEY_G0))) {
            pf_python_repl_interrupt();
            in_set("");
            T->dirty = true;
            continue;
        }
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0 || (ctrl && (k.key == 'd' || k.key == 'D'))) {
            if (!stopping) {
                stopping = true;
                pf_runner_request_stop();
                stop_deadline = esp_timer_get_time() + 3000000;
            }
            continue;
        }
        if (ctrl && (k.key == 'l' || k.key == 'L')) {
            T->count = 0;
            T->scroll = 0;
            term_draw(true, idle);
            continue;
        }
        if (ctrl && (k.key == PF_KEY_UP || k.key == PF_KEY_DOWN)) {
            T->scroll += k.key == PF_KEY_UP ? T_ROWS / 2 : -(T_ROWS / 2);
            if (T->scroll < 0) {
                T->scroll = 0;
            }
            term_draw(false, idle);
            continue;
        }
        if (!idle) {
            continue;                       /* keys while code runs belong to the code */
        }
        T->scroll = 0;
        if (k.key == PF_KEY_ENTER) {
            /* a line of spaces (auto-indent left as is) ends a block like an empty one */
            char *s = T->in;
            while (*s == ' ') {
                s++;
            }
            const char *send = *s ? T->in : "";
            hist_add(send);
            T->hist_pos = T->hist_n;
            strlcpy(last_line, send, sizeof(last_line));
            if (!pf_python_repl_input(send)) {
                continue;
            }
            in_set("");
            /* wait for the echo and the next prompt, then indent a "... " line */
            for (int i = 0; i < 25; i++) {
                vTaskDelay(pdMS_TO_TICKS(8));
                while ((n = pf_log_read(since, buf, sizeof(buf), &next)) > 0) {
                    feed(buf, n);
                    since = next;
                }
                if (pf_python_repl_idle() && T->raw_len == 4) {
                    if (!strncmp(T->raw, "... ", 4)) {
                        auto_indent(last_line);
                    }
                    break;
                }
            }
        } else if (k.key == PF_KEY_BACKSPACE) {
            if (T->cur > 0) {
                /* in leading spaces: back to the previous indent level */
                int del = 1;
                bool lead = true;
                for (int i = 0; i < T->cur; i++) {
                    lead = lead && T->in[i] == ' ';
                }
                if (lead && T->cur % 4 == 0) {
                    del = 4;
                }
                memmove(T->in + T->cur - del, T->in + T->cur, T->in_len - T->cur + 1);
                T->in_len -= del;
                T->cur -= del;
            }
        } else if (k.key == PF_KEY_DELETE) {
            if (T->cur < T->in_len) {
                memmove(T->in + T->cur, T->in + T->cur + 1, T->in_len - T->cur);
                T->in_len--;
            }
        } else if (k.key == PF_KEY_LEFT) {
            T->cur = ctrl ? 0 : T->cur > 0 ? T->cur - 1 : 0;
        } else if (k.key == PF_KEY_RIGHT) {
            T->cur = ctrl ? T->in_len : T->cur < T->in_len ? T->cur + 1 : T->in_len;
        } else if (k.key == PF_KEY_UP) {
            if (T->hist_pos > 0) {
                in_set(T->hist[--T->hist_pos]);
            }
        } else if (k.key == PF_KEY_DOWN) {
            if (T->hist_pos < T->hist_n - 1) {
                in_set(T->hist[++T->hist_pos]);
            } else {
                T->hist_pos = T->hist_n;
                in_set("");
            }
        } else if (k.key == PF_KEY_TAB) {
            complete();
        } else if (k.key >= 0x20 && k.key < 0x7F) {
            char c = (char)k.key;
            in_insert(&c, 1);
        }
        T->dirty = true;
    }
    pf_kbd_flush();
}

static bool term_alloc(void)
{
    T = calloc(1, sizeof(term_t));
    return T != NULL;
}

static void term_free(void)
{
    free(T);
    T = NULL;
}

void python_screen(void)
{
    if (!term_alloc()) {
        const char *l[] = {"not enough memory"};
        message("Python", l, 1, C_ERR);
        return;
    }
    uint32_t since = pf_log_end(), id;
    esp_err_t err = pf_runner_submit_repl(&id);
    if (err != ESP_OK || !wait_repl_started(id)) {
        term_free();
        pf_runner_status_t st;
        pf_runner_get_status(&st);
        const char *l[] = {"Python did not start",
                           err == ESP_ERR_INVALID_STATE ? "an app is running" : st.last.error};
        message("Python", l, 2, C_ERR);
        return;
    }
    python_term("Python", true, since, id);
    term_free();
}

void python_attach(void)
{
    pf_runner_status_t st;
    pf_runner_get_status(&st);
    if (st.state != PF_RUN_RUNNING || !term_alloc()) {
        return;
    }
    /* the browser started it: show what it printed so far */
    uint32_t end = pf_log_end();
    uint32_t since = end > 2048 ? end - 2048 : 0;
    python_term("Python (WebIDE)", false, since, st.run_id);
    term_free();
}
