/*
 * On-device menu. The main task owns the LCD; everything here runs in it.
 *
 * Layout (30 x 16 text cells):
 *   row 0      title bar
 *   rows 2-13  content (12 lines)
 *   row 14     status line
 *   row 15     key hints
 *
 * Keys: up = ; (or fn+;)  down = . (or fn+.)  select = Enter
 *       back / stop = Esc (fn+`), ` , Backspace or the G0 button
 */
#include <dirent.h>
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
#include "ui.h"

#define ROW_TITLE  0
#define ROW_FIRST  2
#define LIST_ROWS  12
#define ROW_STATUS 14
#define ROW_HINT   15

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
    case PF_NET_CONNECTING: snprintf(out, n, "wifi joining %.17s", net.ssid); break;
    default:                snprintf(out, n, "wifi off"); break;
    }
}

static void home_status(void)
{
    char net[24], line[PF_UI_COLS + 1];
    net_line(net, sizeof(net));
    snprintf(line, sizeof(line), "%-21.21s %4uK", net, (unsigned)heap_kb());
    status(C_DIM, line);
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
        int pick = list_menu("Apps", items, n, &sel, " Enter: run  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        run_app(names[pick]);
    }
}

static void info_screen(const char *ttl, void (*fill)(char lines[][PF_UI_COLS + 1], int *n))
{
    title(ttl);
    clear_body();
    hint(" Esc: back");
    pf_kbd_flush();
    while (1) {
        char lines[LIST_ROWS][PF_UI_COLS + 1];
        int n = 0;
        fill(lines, &n);
        for (int i = 0; i < LIST_ROWS; i++) {
            pf_ui_line(ROW_FIRST + i, C_FG, C_BG, i < n ? lines[i] : "");
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(1000)) && k_back(&k)) {
            return;
        }
    }
}

static void fill_webui(char l[][PF_UI_COLS + 1], int *n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "mode: same network (STA)");
    if (net.state == PF_NET_CONNECTED) {
        snprintf(l[i++], PF_UI_COLS + 1, "open in a browser:");
        snprintf(l[i++], PF_UI_COLS + 1, " http://%s", net.ip);
        snprintf(l[i++], PF_UI_COLS + 1, " http://%.18s.local", net.host);
    } else {
        snprintf(l[i++], PF_UI_COLS + 1, "not connected to Wi-Fi");
    }
    i++;
    snprintf(l[i++], PF_UI_COLS + 1, "hotspot + QR: coming in P5");
    snprintf(l[i++], PF_UI_COLS + 1, "web IDE: coming in P6");
    *n = i;
}

static void fill_wifi(char l[][PF_UI_COLS + 1], int *n)
{
    pf_net_status_t net;
    pf_net_get_status(&net);
    int i = 0;
    switch (net.state) {
    case PF_NET_CONNECTED:
        snprintf(l[i++], PF_UI_COLS + 1, "connected: %.19s", net.ssid);
        snprintf(l[i++], PF_UI_COLS + 1, "ip: %s", net.ip);
        break;
    case PF_NET_CONNECTING:
        snprintf(l[i++], PF_UI_COLS + 1, "joining: %.21s", net.ssid);
        snprintf(l[i++], PF_UI_COLS + 1, "retries: %d", net.retries);
        break;
    default:
        snprintf(l[i++], PF_UI_COLS + 1, "not configured");
        break;
    }
    i++;
    snprintf(l[i++], PF_UI_COLS + 1, "scan + password entry");
    snprintf(l[i++], PF_UI_COLS + 1, "with this keyboard: P5");
    *n = i;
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
    static const char *const items[] = {"Run self-test", "Reboot"};
    int sel = 0;
    while (1) {
        int pick = list_menu("Settings", items, 2, &sel, " Enter: select  Esc: back", NULL);
        if (pick < 0) {
            return;
        }
        if (pick == 0) {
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

    static const char *const items[] = {"Apps", "WebUI", "Wi-Fi", "Settings", "About"};
    int sel = 0;
    while (1) {
        char ttl[PF_UI_COLS];
        snprintf(ttl, sizeof(ttl), "CPX          %s", esp_app_get_description()->version);
        int pick = list_menu(ttl, items, 5, &sel, " ;. move  Enter: open", home_status);
        switch (pick) {
        case 0: apps_screen(); break;
        case 1: info_screen("WebUI", fill_webui); break;
        case 2: info_screen("Wi-Fi", fill_wifi); break;
        case 3: settings_screen(); break;
        case 4: info_screen("About", fill_about); break;
        default: break;   /* back on home: stay */
        }
    }
}
