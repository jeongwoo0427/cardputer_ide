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
#include "pf_runner.h"
#include "pf_ui.h"
#include "qrcode.h"
#include "icons.h"
#include "ui.h"

#define ROW_TITLE  0
#define ROW_FIRST  1
#define LIST_ROWS  8
#define ROW_STATUS 9
#define ROW_HINT   10

#define C_BG       PF_BLACK
#define C_FG       PF_WHITE
#define C_DIM      PF_GRAY
#define C_SEL_BG   PF_ORANGE
#define C_BAR      PF_BAR

static const ui_ctx_t *s_ctx;

/* ---------- small helpers ---------- */

static bool k_up(const pf_key_t *k)    { return k->key == PF_KEY_UP || k->key == ';'; }
static bool k_down(const pf_key_t *k)  { return k->key == PF_KEY_DOWN || k->key == '.'; }
static bool k_enter(const pf_key_t *k) { return k->key == PF_KEY_ENTER; }
static bool k_back(const pf_key_t *k)
{
    return k->key == PF_KEY_ESC || k->key == '`' || k->key == PF_KEY_BACKSPACE || k->key == PF_KEY_G0;
}

static size_t heap_kb(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
}

static void title(const char *t)
{
    char line[PF_UI_COLS + 1];
    snprintf(line, sizeof(line), " %s", t);
    pf_ui_line(ROW_TITLE, C_FG, C_BAR, line);
}

static void hint(const char *t)
{
    pf_ui_line(ROW_HINT, C_DIM, C_BG, t);
    pf_ui_fill(0, PF_UI_ROWS * PF_UI_ROW_H, PF_UI_W, PF_UI_H - PF_UI_ROWS * PF_UI_ROW_H, C_BG);
}

static void status(uint16_t color, const char *t)
{
    pf_ui_line(ROW_STATUS, color, C_BG, t);
}

static void clear_body(void)
{
    for (int r = 1; r < ROW_HINT; r++) {
        pf_ui_line(r, C_FG, C_BG, "");
    }
}

static void net_line(char *out, size_t n)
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
static void message(const char *ttl, const char *const lines[], int n, uint16_t color)
{
    title(ttl);
    clear_body();
    for (int i = 0; i < n && i < LIST_ROWS; i++) {
        pf_ui_line(ROW_FIRST + i, i == 0 ? color : C_FG, C_BG, lines[i]);
    }
    hint(" any key: back");
    pf_kbd_flush();
    pf_key_t k;
    while (!pf_kbd_get(&k, portMAX_DELAY)) {
    }
}

/* ---------- list widget ---------- */

typedef void (*status_fn)(void);

/* Returns the chosen index, or -1 for back. *sel keeps the cursor. */
static int list_menu(const char *ttl, const char *const items[], int n, int *sel,
                     const char *hint_text, status_fn refresh)
{
    int top = 0, drawn_sel = -1, drawn_top = -1;
    title(ttl);
    clear_body();
    hint(hint_text);
    int64_t next_refresh = 0;
    while (1) {
        if (*sel >= n) {
            *sel = n ? n - 1 : 0;
        }
        if (*sel < top) {
            top = *sel;
        } else if (*sel >= top + LIST_ROWS) {
            top = *sel - LIST_ROWS + 1;
        }
        if (*sel != drawn_sel || top != drawn_top) {
            for (int i = 0; i < LIST_ROWS; i++) {
                int idx = top + i;
                char line[PF_UI_COLS + 1] = "";
                if (idx < n) {
                    snprintf(line, sizeof(line), " %s", items[idx]);
                }
                bool on = idx == *sel && idx < n;
                pf_ui_line(ROW_FIRST + i, on ? PF_BLACK : C_FG, on ? C_SEL_BG : C_BG, line);
            }
            drawn_sel = *sel;
            drawn_top = top;
        }
        if (refresh && esp_timer_get_time() >= next_refresh) {
            refresh();
            next_refresh = esp_timer_get_time() + 1000000;
        }
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(250))) {
            continue;
        }
        if (k_up(&k) && *sel > 0) {
            (*sel)--;
        } else if (k_down(&k) && *sel < n - 1) {
            (*sel)++;
        } else if (k_enter(&k) && n > 0) {
            return *sel;
        } else if (k_back(&k)) {
            return -1;
        }
    }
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
        pf_ui_line(ROW_FIRST + i, PF_GREEN, C_BG, s_con[idx]);
    }
}

static void run_app(const char *app)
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
        const char *l[] = {"cannot start app", err == ESP_ERR_INVALID_STATE ? "another app is running" : "bad app name"};
        message(ttl, l, 2, PF_RED);
        return;
    }
    hint(" Esc/G0: stop");
    status(PF_YELLOW, "running...");
    pf_kbd_flush();

    bool running = true;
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
        if (dirty) {
            con_draw();
        }

        pf_runner_status_t st;
        pf_runner_get_status(&st);
        if (running && st.done_id >= id) {
            running = false;
            const pf_run_result_t *r = &st.last;
            char line[PF_UI_COLS + 1];
            if (r->err == 0) {
                snprintf(line, sizeof(line), "rc=%d %lldms used %uK", r->exit_code,
                         (long long)(r->run_us / 1000), (unsigned)((r->heap_before - r->heap_loaded) / 1024));
                status(r->exit_code == 0 ? PF_GREEN : PF_YELLOW, line);
            } else {
                snprintf(line, sizeof(line), "%.30s", r->error);
                status(PF_RED, line);
            }
            hint(" Enter: run again  Esc: back");
        }
        if (running && stop_deadline && esp_timer_get_time() > stop_deadline) {
            status(PF_RED, "app won't stop: restarting");
            pf_crumb_set("stop:timeout");
            vTaskDelay(pdMS_TO_TICKS(800));
            esp_restart();
        }

        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(40))) {
            continue;
        }
        if (k_back(&k)) {
            if (!running) {
                return;
            }
            if (!stop_deadline) {
                pf_runner_request_stop();
                stop_deadline = esp_timer_get_time() + 3000000;
                status(PF_YELLOW, "stopping...");
            }
        } else if (!running && k_enter(&k)) {
            goto again;
        }
    }
}

/* ---------- screens ---------- */

static bool confirm(const char *ttl, const char *q1, const char *q2);

#define MAX_APPS 40

static void apps_screen(void)
{
    static char names[MAX_APPS][PF_APP_NAME_MAX + 1];
    static char labels[MAX_APPS][PF_UI_COLS + 1];
    const char *items[MAX_APPS];
    int sel = 0;

    while (1) {
        int n = 0;
        DIR *dir = opendir(PF_APP_DIR);
        if (dir) {
            struct dirent *e;
            while ((e = readdir(dir)) && n < MAX_APPS) {
                size_t len = strlen(e->d_name);
                const char *kind;
                size_t ext;
                if (len > 5 && strcasecmp(e->d_name + len - 5, ".wasm") == 0) {
                    kind = "C";
                    ext = 5;
                } else if (len > 3 && strcasecmp(e->d_name + len - 3, ".py") == 0) {
                    kind = "PY";
                    ext = 3;
                } else if (len > 4 && strcasecmp(e->d_name + len - 4, ".elf") == 0) {
                    kind = "ELF";
                    ext = 4;
                } else {
                    continue;
                }
                if (len - ext > PF_APP_NAME_MAX) {
                    continue;
                }
                memcpy(names[n], e->d_name, len - ext);
                names[n][len - ext] = '\0';
                char path[300];
                struct stat st;
                snprintf(path, sizeof(path), "%s/%s", PF_APP_DIR, e->d_name);
                unsigned kb = stat(path, &st) == 0 ? (unsigned)((st.st_size + 1023) / 1024) : 0;
                snprintf(labels[n], sizeof(labels[n]), "%-19.19s %-3s %3uK", names[n], kind, kb);
                items[n] = labels[n];
                n++;
            }
            closedir(dir);
        }
        if (n == 0) {
            const char *l[] = {"no apps on the SD card", "", "add apps to cpx/apps/", "(web IDE comes in P6)"};
            message("Apps", l, 4, PF_YELLOW);
            return;
        }
        int pick = list_menu("Apps", items, n, &sel, " Enter: options  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        static const char *const ops[] = {"Run", "Delete"};
        int op_sel = 0;
        char ttl[PF_UI_COLS];
        snprintf(ttl, sizeof(ttl), "Apps: %.23s", names[pick]);
        int op = list_menu(ttl, ops, 2, &op_sel, " Enter: select  Esc: back", NULL);
        if (op == 0) {
            run_app(names[pick]);
        } else if (op == 1 && confirm(ttl, "delete this app?", "(source in cpx/src is kept)")) {
            static const char *const ext[] = {"wasm", "py", "elf"};
            int gone = 0;
            for (int e = 0; e < 3; e++) {
                char path[96];
                snprintf(path, sizeof(path), "%s/%s.%s", PF_APP_DIR, names[pick], ext[e]);
                gone += unlink(path) == 0;
            }
            status(gone ? PF_GREEN : PF_RED, gone ? "deleted" : "delete failed");
            vTaskDelay(pdMS_TO_TICKS(600));
        }
    }
}

#define INFO_MAX 16
static void info_screen(const char *ttl, void (*fill)(char lines[][PF_UI_COLS + 1], int *n))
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
            pf_ui_line(ROW_FIRST + i, C_FG, C_BG, top + i < n ? lines[top + i] : "");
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

static void fill_wifi(char l[][PF_UI_COLS + 1], int *n);

/* Yes/no question. Enter = yes. */
static bool confirm(const char *ttl, const char *q1, const char *q2)
{
    title(ttl);
    clear_body();
    pf_ui_line(ROW_FIRST, PF_YELLOW, C_BG, q1);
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
static bool text_input(const char *ttl, const char *prompt, char *buf, size_t max, bool secret)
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
            pf_ui_line(TI_ROW + r, PF_WHITE, PF_DKGRAY, line);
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
                snprintf(l3, sizeof(l3), "web  http://%.17s.local", st.host);
                const char *l[] = {l1, "", l2, l3, "", st.nvs_ok ? "saved on this device" : "NOT saved (NVS unavailable)"};
                message(ttl, l, 6, PF_GREEN);
                return true;
            }
            snprintf(l1, sizeof(l1), "failed: %.22s", pf_net_reason_str(st.last_reason));
            const char *l[] = {l1, "", "check the password and that", "the network is 2.4 GHz"};
            message(ttl, l, 4, PF_RED);
            return false;
        }
        char line[PF_UI_COLS + 1];
        snprintf(line, sizeof(line), "connecting %c", spin[t % 4]);
        pf_ui_line(ROW_FIRST + 1, PF_YELLOW, C_BG, line);
        if (esp_timer_get_time() > deadline) {
            const char *l[] = {"no answer from the network", "", "it keeps trying in the", "background"};
            message(ttl, l, 4, PF_RED);
            return false;
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(250)) && (k.key == PF_KEY_ESC || k.key == PF_KEY_G0)) {
            return false;   /* stop watching; the attempt finishes by itself */
        }
    }
}

/* Ask for a password (unless open/saved) and join. */
static void join_network(const char *ssid, bool open, bool use_saved)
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
                return;
            }
        }
        if (pf_net_join(ssid, p, &id) != ESP_OK) {
            const char *l[] = {"cannot join", "", "password must be 8-63 chars"};
            message(ttl, l, 3, PF_RED);
            return;
        }
        if (join_wait(ssid, id) || open) {
            return;
        }
        use_saved = false;   /* wrong saved password: ask */
        if (!confirm(ttl, "try another password?", NULL)) {
            return;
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

static void scan_screen(void)
{
    static pf_net_ap_t aps[MAX_APS];
    static char labels[MAX_APS + 2][PF_UI_COLS + 1];
    const char *items[MAX_APS + 2];
    int sel = 0;

    while (1) {
        title("Wi-Fi: scan");
        clear_body();
        hint(" scanning...");
        pf_ui_line(ROW_FIRST + 1, PF_YELLOW, C_BG, "looking for networks...");
        int n = pf_net_scan(aps, MAX_APS);
        if (n < 0) {
            const char *l[] = {"scan failed", "", "try again in a moment"};
            message("Wi-Fi: scan", l, 3, PF_RED);
            return;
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
            return;
        }
        if (pick == n) {
            continue;
        }
        if (pick == n + 1) {
            static char ssid[33];
            ssid[0] = '\0';
            if (text_input("Wi-Fi: hidden network", "network name (SSID)", ssid, sizeof(ssid), false) && ssid[0]) {
                join_network(ssid, false, false);
                return;
            }
            continue;
        }
        join_network(aps[pick].ssid, aps[pick].open, aps[pick].saved);
        return;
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
            message("Wi-Fi: saved", l, 3, PF_YELLOW);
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

static void wifi_status_refresh(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    char line[PF_UI_COLS + 1];
    switch (st.state) {
    case PF_NET_CONNECTED:  snprintf(line, sizeof(line), "on %.16s %ddBm", st.ssid, st.rssi); break;
    case PF_NET_CONNECTING: snprintf(line, sizeof(line), "joining %.21s", st.ssid); break;
    case PF_NET_FAILED:     snprintf(line, sizeof(line), "failed: %.21s", pf_net_reason_str(st.last_reason)); break;
    case PF_NET_SEARCHING:  snprintf(line, sizeof(line), "searching saved networks"); break;
    default:                snprintf(line, sizeof(line), "not set up: Scan & join"); break;
    }
    status(st.state == PF_NET_CONNECTED ? PF_GREEN : C_DIM, line);
}

static void wifi_screen(void)
{
    static const char *const items[] = {"Scan & join", "Saved networks", "Status"};
    int sel = 0;
    while (1) {
        int pick = list_menu("Wi-Fi", items, 3, &sel, " Enter: open  Esc: back", wifi_status_refresh);
        switch (pick) {
        case 0: scan_screen(); break;
        case 1: saved_screen(); break;
        case 2: info_screen("Wi-Fi: status", fill_wifi); break;
        default: return;
        }
    }
}

static void fill_wifi(char l[][PF_UI_COLS + 1], int *n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    int i = 0;
    switch (net.state) {
    case PF_NET_CONNECTED:
        snprintf(l[i++], PF_UI_COLS + 1, "connected: %.19s", net.ssid);
        snprintf(l[i++], PF_UI_COLS + 1, "ip:     %s", net.ip);
        snprintf(l[i++], PF_UI_COLS + 1, "signal: %d dBm", net.rssi);
        break;
    case PF_NET_CONNECTING:
        snprintf(l[i++], PF_UI_COLS + 1, "joining: %.21s", net.ssid);
        break;
    case PF_NET_SEARCHING:
        snprintf(l[i++], PF_UI_COLS + 1, "searching for saved networks");
        break;
    case PF_NET_FAILED:
        snprintf(l[i++], PF_UI_COLS + 1, "failed: %.22s", net.ssid);
        break;
    default:
        snprintf(l[i++], PF_UI_COLS + 1, "no saved network");
        break;
    }
    if (net.last_reason && net.state != PF_NET_CONNECTED) {
        snprintf(l[i++], PF_UI_COLS + 1, "last: %.24s", pf_net_reason_str(net.last_reason));
    }
    snprintf(l[i++], PF_UI_COLS + 1, "saved networks: %d", net.saved_count);
    snprintf(l[i++], PF_UI_COLS + 1, "name:   %.18s.local", net.host);
    snprintf(l[i++], PF_UI_COLS + 1, "hotspot: %s", net.ap_on ? net.ap_ssid : "off");
    snprintf(l[i++], PF_UI_COLS + 1, "storage: %s", net.nvs_ok ? "NVS (cpx)" : "NOT SAVED");
    *n = i;
}

static void fill_webui(char l[][PF_UI_COLS + 1], int *n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    int i = 0;
    if (net.state == PF_NET_CONNECTED) {
        snprintf(l[i++], PF_UI_COLS + 1, "on %.27s:", net.ssid);
        snprintf(l[i++], PF_UI_COLS + 1, " http://%s", net.ip);
        snprintf(l[i++], PF_UI_COLS + 1, " http://%.18s.local", net.host);
    } else {
        snprintf(l[i++], PF_UI_COLS + 1, "router: not connected");
    }
    i++;
    if (net.ap_on) {
        snprintf(l[i++], PF_UI_COLS + 1, "hotspot %s", net.ap_ssid);
        snprintf(l[i++], PF_UI_COLS + 1, " password %s", net.ap_pass);
        snprintf(l[i++], PF_UI_COLS + 1, " http://" PF_NET_AP_IP);
        snprintf(l[i++], PF_UI_COLS + 1, " clients: %d", net.ap_clients);
    } else {
        snprintf(l[i++], PF_UI_COLS + 1, "hotspot: off");
    }
    *n = i;
}

/* ---- QR codes ---- */

typedef struct {
    int x, y, box;    /* top-left and side of the white box, in pixels */
    int scale;
} qr_place_t;

static void qr_draw_cb(esp_qrcode_handle_t q, void *user)
{
    qr_place_t *p = user;
    int size = esp_qrcode_get_size(q);
    int scale = p->box / (size + 4);      /* 2-module quiet zone each side */
    if (scale > 3) {
        scale = 3;
    }
    if (scale < 1) {
        scale = 1;
    }
    p->scale = scale;
    int off = (p->box - size * scale) / 2;
    pf_ui_fill(p->x, p->y, p->box, p->box, PF_WHITE);
    for (int y = 0; y < size; y++) {
        int x = 0;
        while (x < size) {
            if (!esp_qrcode_get_module(q, x, y)) {
                x++;
                continue;
            }
            int run = 1;
            while (x + run < size && esp_qrcode_get_module(q, x + run, y)) {
                run++;
            }
            pf_ui_fill(p->x + off + x * scale, p->y + off + y * scale, run * scale, scale, PF_BLACK);
            x += run;
        }
    }
}

static bool qr_draw(int x, int y, int box, const char *text)
{
    qr_place_t place = {.x = x, .y = y, .box = box};
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func_with_cb = qr_draw_cb;
    cfg.user_data = &place;
    cfg.max_qrcode_version = 6;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_LOW;
    return esp_qrcode_generate(&cfg, text) == ESP_OK;
}

/* Escape ; , : \ " for the WIFI: QR format. */
static void wifi_qr_escape(char *out, size_t max, const char *s)
{
    size_t n = 0;
    for (; *s && n + 2 < max; s++) {
        if (strchr("\\;,:\"", *s)) {
            out[n++] = '\\';
        }
        out[n++] = *s;
    }
    out[n] = '\0';
}

static void qr_screen(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    title("WebUI: QR codes");
    clear_body();
    hint(" any key: back");
    const int box = 92, top = 14;
    char text[160];
    if (st.ap_on) {
        char es[70], ep[140];
        wifi_qr_escape(es, sizeof(es), st.ap_ssid);
        wifi_qr_escape(ep, sizeof(ep), st.ap_pass);
        snprintf(text, sizeof(text), "WIFI:T:WPA;S:%s;P:%s;;", es, ep);
        qr_draw(14, top, box, text);
        qr_draw(130, top, box, "http://" PF_NET_AP_IP "/");
        pf_ui_text(14, top + box + 2, 1, C_FG, C_BG, "1 join wifi");
        pf_ui_text(130, top + box + 2, 1, C_FG, C_BG, "2 open page");
        char line[PF_UI_COLS + 1];
        snprintf(line, sizeof(line), "%s / %s", st.ap_ssid, st.ap_pass);
        pf_ui_line(ROW_HINT, PF_YELLOW, C_BG, line);
    } else if (st.state == PF_NET_CONNECTED) {
        snprintf(text, sizeof(text), "http://%s/", st.ip);
        qr_draw(72, top, box, text);
        char line[PF_UI_COLS + 1];
        snprintf(line, sizeof(line), "open page: %s", text);
        pf_ui_line(ROW_HINT, C_FG, C_BG, line);
    } else {
        const char *l[] = {"nothing to show", "", "join a network (Wi-Fi) or", "turn the hotspot on"};
        message("WebUI: QR codes", l, 4, PF_YELLOW);
        return;
    }
    pf_kbd_flush();
    pf_key_t k;
    while (!pf_kbd_get(&k, portMAX_DELAY)) {
    }
}

static void webui_status_refresh(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    char line[PF_UI_COLS + 1];
    if (st.state == PF_NET_CONNECTED) {
        snprintf(line, sizeof(line), "http://%s", st.ip);
    } else if (st.ap_on) {
        snprintf(line, sizeof(line), "hotspot %s  %d on", st.ap_ssid, st.ap_clients);
    } else {
        snprintf(line, sizeof(line), "offline");
    }
    status(C_DIM, line);
}

static void webui_screen(void)
{
    int sel = 0;
    while (1) {
        pf_net_status_t st;
        pf_net_get_status(&st);
        bool locked = pf_auth_required();
        const char *items[] = {"Addresses", "QR codes", st.ap_on ? "Hotspot: ON  (turn off)" : "Hotspot: OFF (turn on)",
                               locked ? "Web password: change" : "Web password: set", "Web password: remove"};
        int pick = list_menu("WebUI", items, locked ? 5 : 4, &sel, " Enter: select  Esc: back", webui_status_refresh);
        switch (pick) {
        case 0: info_screen("WebUI: addresses", fill_webui); break;
        case 1: qr_screen(); break;
        case 2:
            status(PF_YELLOW, st.ap_on ? "stopping hotspot..." : "starting hotspot...");
            if (pf_net_hotspot(!st.ap_on) == ESP_OK && !st.ap_on) {
                qr_screen();
            }
            break;
        case 3: {
            static char pw[33], pw2[33];
            pw[0] = pw2[0] = '\0';
            if (!text_input("WebUI: password", "new web IDE password", pw, sizeof(pw), true)) {
                break;
            }
            if (strlen(pw) < 4) {
                const char *l[] = {"too short", "", "use at least 4 characters"};
                message("WebUI: password", l, 3, PF_RED);
                break;
            }
            if (!text_input("WebUI: password", "type it again", pw2, sizeof(pw2), true)) {
                break;
            }
            if (strcmp(pw, pw2) != 0) {
                const char *l[] = {"the two do not match", "", "nothing changed"};
                message("WebUI: password", l, 3, PF_RED);
                break;
            }
            esp_err_t err = pf_auth_set_password(pw);
            const char *ok[] = {"password set", "", "the web IDE asks for it now;", "open sessions were signed out"};
            const char *bad[] = {"could not save", "", "(settings storage unavailable)"};
            message("WebUI: password", err == ESP_OK ? ok : bad, err == ESP_OK ? 4 : 3, err == ESP_OK ? PF_GREEN : PF_RED);
            memset(pw, 0, sizeof(pw));
            memset(pw2, 0, sizeof(pw2));
            break;
        }
        case 4:
            if (confirm("WebUI: password", "remove the web password?", "(anyone on the network can edit)")) {
                pf_auth_set_password(NULL);
            }
            break;
        default: return;
        }
    }
}

static void fill_about(char l[][PF_UI_COLS + 1], int *n)
{
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *part = esp_ota_get_running_partition();
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "CPX platform %s", app->version);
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
    snprintf(l[i++], PF_UI_COLS + 1, "uptime %llus", (unsigned long long)(esp_timer_get_time() / 1000000));
    *n = i;
}

static void settings_screen(void)
{
    int sel = 0;
    while (1) {
        pf_net_status_t st;
        pf_net_get_status(&st);
        const char *items[] = {
            st.ap_auto ? "Auto hotspot: ON" : "Auto hotspot: OFF",
            "Run self-test",
            "Reboot",
        };
        int pick = list_menu("Settings", items, 3, &sel, " Enter: select  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
            pf_net_set_ap_auto(!st.ap_auto);
        } else if (pick == 1) {
            char path[64];
            if (pf_app_find("selftest", path, sizeof(path)) == PF_APP_NONE) {
                const char *l[] = {"selftest app not found", "", "expected cpx/apps/selftest.wasm"};
                message("Settings", l, 3, PF_YELLOW);
            } else {
                run_app("selftest");
            }
        } else {
            status(PF_YELLOW, "restarting...");
            vTaskDelay(pdMS_TO_TICKS(300));
            esp_restart();
        }
    }
}


/* ---------- home: icon carousel ---------- */

typedef struct {
    const uint16_t *icon;
    const char *name;
} home_item_t;

static const home_item_t HOME[] = {
    {icon_apps, "Apps"}, {icon_webui, "WebUI"}, {icon_wifi, "Wi-Fi"},
    {icon_settings, "Settings"}, {icon_about, "About"},
};
#define HOME_N    5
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
    switch (sel) {
    case 0: snprintf(out, n, "%d apps on the SD card", count_apps()); break;
    case 1:
        if (net.state == PF_NET_CONNECTED) {
            snprintf(out, n, "http://%s", net.ip);
        } else if (net.ap_on) {
            snprintf(out, n, "hotspot %s", net.ap_ssid);
        } else {
            snprintf(out, n, "offline");
        }
        break;
    case 2:
        if (net.state == PF_NET_CONNECTED) {
            snprintf(out, n, "%.20s  %ddBm", net.ssid, net.rssi);
        } else {
            snprintf(out, n, net.saved_count ? "searching..." : "not set up");
        }
        break;
    case 3: snprintf(out, n, "hotspot, password, reboot"); break;
    default: snprintf(out, n, "v%s  heap %uK", esp_app_get_description()->version, (unsigned)heap_kb()); break;
    }
}

static void home_title(void)
{
    char net[24], line[PF_UI_COLS + 1];
    net_line(net, sizeof(net));
    snprintf(line, sizeof(line), " CPX %24.24s", net);
    pf_ui_line(ROW_TITLE, C_FG, C_BAR, line);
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
    pf_ui_text_aa(0, HINT_Y, &pf_font_s, PF_RGB(110, 116, 132), C_HOME_BG, "  ,/ or fn+arrows    Enter");
}

static float ease_out(float t)
{
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

/* Returns the chosen item (0..HOME_N-1). *sel keeps the position. */
static int home_screen(int *sel)
{
    float pos = (float)*sel;
    home_title();
    pf_ui_render(BAND_Y - 1, BAND_H + 1, carousel_draw, &pos);
    home_text(*sel);
    home_hint();
    pf_kbd_flush();
    int64_t next_refresh = esp_timer_get_time() + 1000000;
    while (1) {
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(200))) {
            if (esp_timer_get_time() >= next_refresh) {
                home_title();
                char d[PF_UI_COLS + 1];
                home_detail(*sel, d, sizeof(d));
                pf_ui_text_center(SUB_Y, &pf_font_s, C_DIM, C_HOME_BG, d);
                next_refresh = esp_timer_get_time() + 1000000;
            }
            continue;
        }
        int dir = 0;
        if (k.key == PF_KEY_LEFT || k.key == ',' || k_up(&k)) {
            dir = -1;
        } else if (k.key == PF_KEY_RIGHT || k.key == '/' || k_down(&k)) {
            dir = 1;
        } else if (k_enter(&k)) {
            return *sel;
        } else if (k.key >= '1' && k.key < '1' + HOME_N) {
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
    if (ctx->crash.crashed) {
        char l1[PF_UI_COLS + 1], l2[PF_UI_COLS + 1];
        snprintf(l1, sizeof(l1), "%.30s", pf_reset_reason_str(ctx->crash.reason));
        snprintf(l2, sizeof(l2), "at %.27s", ctx->crash.where[0] ? ctx->crash.where : "?");
        const char *l[] = {"last run crashed:", l1, l2, "", "details: About, serial log"};
        message("CPX", l, 5, PF_RED);
    }

    int sel = 0;
    while (1) {
        pf_ui_clear(C_HOME_BG);
        int pick = home_screen(&sel);
        pf_ui_clear(C_BG);
        switch (pick) {
        case 0: apps_screen(); break;
        case 1: webui_screen(); break;
        case 2: wifi_screen(); break;
        case 3: settings_screen(); break;
        case 4: info_screen("About", fill_about); break;
        default: break;   /* back on home: stay */
        }
    }
}
