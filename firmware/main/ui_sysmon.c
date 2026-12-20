/*
 * Settings > System monitor (overview, battery graph, tasks) and
 * Settings > Auto start (an app that runs right after boot).
 *
 * Auto start safety:
 *   - Esc during the 2 s countdown at boot skips it.
 *   - If the device crashed while the auto-started app ran, twice in a row,
 *     auto start turns itself off.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/temperature_sensor.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "pf_board.h"
#include "pf_crumb.h"
#include "pf_net.h"
#include "pf_runner.h"
#include "pf_usb.h"
#include "ui_priv.h"

static const char *TAG = "sysmon";

/* ---------- battery history: one sample every 30 s, last 60 (30 min) ---------- */

#define HIST_N   60
#define HIST_US  (30 * 1000000LL)
static uint16_t s_hist[HIST_N];
static int s_hist_n, s_hist_i;

static void hist_sample(void *arg)
{
    pf_battery_t b;
    pf_board_battery(&b);
    if (!b.present) {
        return;
    }
    s_hist[s_hist_i] = (uint16_t)b.mv;
    s_hist_i = (s_hist_i + 1) % HIST_N;
    if (s_hist_n < HIST_N) {
        s_hist_n++;
    }
}

void ui_sysmon_start(void)
{
    static esp_timer_handle_t t;
    if (t) {
        return;
    }
    const esp_timer_create_args_t a = {.callback = hist_sample, .name = "bat_hist"};
    if (esp_timer_create(&a, &t) == ESP_OK) {
        esp_timer_start_periodic(t, HIST_US);
    }
    hist_sample(NULL);
}

/* ---------- system monitor ---------- */

static temperature_sensor_handle_t s_temp;

static float chip_temp(void)
{
    if (!s_temp) {
        temperature_sensor_config_t c = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&c, &s_temp) != ESP_OK) {
            s_temp = NULL;
            return -100;
        }
        temperature_sensor_enable(s_temp);
    }
    float t = -100;
    temperature_sensor_get_celsius(s_temp, &t);
    return t;
}

static void gauge(int row, int used_pct, uint16_t color)
{
    int x0 = 8, w = PF_UI_W - 16, y = row * PF_UI_ROW_H + 3;
    int f = w * used_pct / 100;
    pf_ui_fill(x0, y, f, 6, color);
    pf_ui_fill(x0 + f, y, w - f, 6, C_TILE);
}

static void overview(void)
{
    char l[PF_UI_COLS + 1];
    size_t total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t fr = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t mn = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t lg = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    int row = ROW_FIRST;
    snprintf(l, sizeof(l), " Memory %uK free of %uK", (unsigned)(fr / 1024), (unsigned)(total / 1024));
    pf_ui_line(row++, C_FG, C_BG, l);
    pf_ui_line(row, C_FG, C_BG, "");
    int used = total ? (int)((total - fr) * 100 / total) : 0;
    gauge(row++, used, used > 85 ? C_ERR : used > 70 ? C_WARN : C_OK);
    snprintf(l, sizeof(l), " Largest %uK  lowest %uK", (unsigned)(lg / 1024), (unsigned)(mn / 1024));
    pf_ui_line(row++, C_DIM, C_BG, l);

    float t = chip_temp();
    int64_t up = esp_timer_get_time() / 1000000;
    char tt[12];
    if (t > -50) {
        snprintf(tt, sizeof(tt), "%.0fC", t);
    } else {
        snprintf(tt, sizeof(tt), "-");
    }
    if (up >= 3600) {
        snprintf(l, sizeof(l), " Chip %s  up %lldh %02lldm", tt, up / 3600, up / 60 % 60);
    } else {
        snprintf(l, sizeof(l), " Chip %s  up %lldm %02llds", tt, up / 60, up % 60);
    }
    pf_ui_line(row++, C_FG, C_BG, l);

    pf_battery_t b;
    pf_board_battery(&b);
    if (b.present) {
        snprintf(l, sizeof(l), " Battery %d%% %d.%02dV%s", b.pct, b.mv / 1000, b.mv % 1000 / 10,
                 b.charging ? " charging" : b.usb ? " USB" : "");
    } else {
        snprintf(l, sizeof(l), " Battery: none");
    }
    pf_ui_line(row++, C_FG, C_BG, l);

    pf_net_status_t net;
    pf_net_get_status(&net);
    if (net.state == PF_NET_CONNECTED && net.mode == PF_NET_MODE_WIFI) {
        snprintf(l, sizeof(l), " Wi-Fi %.14s %ddBm", net.ssid, net.rssi);
    } else if (net.ap_on) {
        snprintf(l, sizeof(l), " Wi-Fi: hotspot, %d on it", net.ap_clients);
    } else {
        snprintf(l, sizeof(l), " Wi-Fi: %s", net.mode == PF_NET_MODE_OFF ? "off" : "not connected");
    }
    pf_ui_line(row++, C_FG, C_BG, l);

    uint64_t tot = 0, free_b = 0;
    if (ui_ctx()->sd_ok && esp_vfs_fat_info("/sdcard", &tot, &free_b) == ESP_OK && tot) {
        snprintf(l, sizeof(l), " SD %.1f of %.1f GB used", (double)(tot - free_b) / 1e9, (double)tot / 1e9);
    } else {
        snprintf(l, sizeof(l), " SD: none");
    }
    pf_ui_line(row++, C_FG, C_BG, l);

    snprintf(l, sizeof(l), " Reset: %.21s", pf_reset_reason_str(ui_ctx()->crash.reason));
    pf_ui_line(row++, C_DIM, C_BG, l);
}

static void graph(void)
{
    char l[PF_UI_COLS + 1];
    int n = s_hist_n;
    int lo = 5000, hi = 0;
    for (int i = 0; i < n; i++) {
        int v = s_hist[(s_hist_i - n + i + HIST_N) % HIST_N];
        lo = v < lo ? v : lo;
        hi = v > hi ? v : hi;
    }
    if (n) {
        if (hi - lo < 60) {                 /* at least 60 mV tall */
            int mid = (hi + lo) / 2;
            lo = mid - 30;
            hi = mid + 30;
        }
        snprintf(l, sizeof(l), " Battery, last %d min", (n + 1) / 2);
    } else {
        snprintf(l, sizeof(l), " Battery: no samples yet");
    }
    pf_ui_line(ROW_FIRST, C_FG, C_BG, l);
    for (int r = ROW_FIRST + 1; r < ROW_STATUS; r++) {
        pf_ui_line(r, C_FG, C_BG, "");
    }
    const int gx = 8, gw = PF_UI_W - 16, gy = (ROW_FIRST + 1) * PF_UI_ROW_H + 2, gh = 7 * PF_UI_ROW_H - 6;
    pf_ui_fill(gx, gy, gw, gh, C_TILE);
    if (n < 1) {
        return;
    }
    int bw = gw / HIST_N;
    for (int i = 0; i < n; i++) {
        int v = s_hist[(s_hist_i - n + i + HIST_N) % HIST_N];
        int h = (v - lo) * (gh - 2) / (hi - lo) + 1;
        int x = gx + gw - (n - i) * bw;
        pf_ui_fill(x, gy + gh - h, bw > 1 ? bw - 1 : 1, h, C_OK);
    }
    char top[12], bot[12];
    snprintf(top, sizeof(top), "%d.%02dV", hi / 1000, hi % 1000 / 10);
    snprintf(bot, sizeof(bot), "%d.%02dV", lo / 1000, lo % 1000 / 10);
    pf_ui_text_aa(gx + 2, gy + 1, &pf_font_s, C_DIM, C_TILE, top);
    pf_ui_text_aa(gx + 2, gy + gh - 13, &pf_font_s, C_DIM, C_TILE, bot);
}

/* page 3: every task and the least stack it had free (the smallest first) */
#define MAX_TASKS 32
static int tasks(int top)
{
    static pf_task_stat_t t[MAX_TASKS];
    int n = pf_board_task_stats(t, MAX_TASKS);
    char l[PF_UI_COLS + 1];
    if (!n) {
        pf_ui_line(ROW_FIRST, C_DIM, C_BG, " task list not built in");
        return 0;
    }
    if (top > n - (LIST_ROWS - 1)) {
        top = n - (LIST_ROWS - 1);
    }
    if (top < 0) {
        top = 0;
    }
    snprintf(l, sizeof(l), " %d tasks  stack left (least)", n);
    pf_ui_line(ROW_FIRST, C_DIM, C_BG, l);
    for (int r = 0; r < LIST_ROWS - 1; r++) {
        int i = top + r;
        if (i >= n) {
            pf_ui_line(ROW_FIRST + 1 + r, C_FG, C_BG, "");
            continue;
        }
        snprintf(l, sizeof(l), " %-15.15s %5uB p%u", t[i].name, (unsigned)t[i].stack_free, t[i].prio);
        pf_ui_line(ROW_FIRST + 1 + r, t[i].stack_free < 512 ? C_ERR : t[i].stack_free < 1024 ? C_WARN : C_FG, C_BG, l);
    }
    return top;
}

void sysmon_screen(void)
{
    int page = 0, top = 0;
    static const char *const HINTS[] = {" > battery graph   Esc: back", " < > pages         Esc: back",
                                        " ;. scroll  < >    Esc: back"};
    title("System monitor");
    clear_body();
    pf_kbd_flush();
    while (1) {
        hint(HINTS[page]);
        if (page == 0) {
            overview();
        } else if (page == 1) {
            graph();
        } else {
            top = tasks(top);
        }
        status(C_DIM, page == 0 ? "Page 1 of 3" : page == 1 ? "Page 2 of 3  (every 30 s)" : "Page 3 of 3  tasks");
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(1000))) {
            draw_sys_icons(false);
            continue;
        }
        if (k_back(&k)) {
            return;
        }
        if (page == 2 && (k_up(&k) || k_down(&k))) {
            top += k_up(&k) ? -1 : 1;
        } else if (k_left(&k) || k_right(&k) || k_enter(&k) || k_up(&k) || k_down(&k)) {
            page = (page + (k_left(&k) ? 2 : 1)) % 3;
            top = 0;
            clear_body();
        }
    }
}

/* ---------- auto start ---------- */

#define NVS_NS     "cide"
#define APPS_DIR   "/sdcard/CardputerIDE/apps"

void ui_autostart_name(char *out, size_t n)
{
    out[0] = '\0';
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = n;
        if (nvs_get_str(h, "autostart", out, &len) != ESP_OK) {
            out[0] = '\0';
        }
        nvs_close(h);
    }
}

static void nvs_set(const char *key, const char *str, int u8)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    if (str) {
        if (str[0]) {
            nvs_set_str(h, key, str);
        } else {
            nvs_erase_key(h, key);
        }
    } else {
        nvs_set_u8(h, key, (uint8_t)u8);
    }
    nvs_commit(h);
    nvs_close(h);
}

static uint8_t nvs_u8(const char *key)
{
    uint8_t v = 0;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, key, &v);
        nvs_close(h);
    }
    return v;
}

#define AS_MAX 24
void autostart_screen(void)
{
    char (*names)[32] = calloc(AS_MAX, 32);
    char (*rows)[PF_UI_COLS + 1] = calloc(AS_MAX + 1, PF_UI_COLS + 1);
    if (!names || !rows) {
        free(names);
        free(rows);
        return;
    }
    int n = 0;
    DIR *d = opendir(APPS_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && n < AS_MAX) {
            const char *dot = strrchr(e->d_name, '.');
            if (!dot || (strcasecmp(dot, ".wasm") && strcasecmp(dot, ".py") && strcasecmp(dot, ".elf"))) {
                continue;
            }
            int bl = (int)(dot - e->d_name);
            if (bl <= 0 || bl >= 32) {
                continue;
            }
            char nm[32];
            snprintf(nm, sizeof(nm), "%.*s", bl, e->d_name);
            bool dup = false;
            for (int i = 0; i < n; i++) {
                dup |= strcmp(names[i], nm) == 0;
            }
            if (!dup) {
                strlcpy(names[n++], nm, 32);
            }
        }
        closedir(d);
    }
    char cur[32];
    ui_autostart_name(cur, sizeof(cur));
    const char *items[AS_MAX + 3];
    int sel = 0;
    snprintf(rows[0], PF_UI_COLS + 1, "(%c) Off", cur[0] ? ' ' : '*');
    items[0] = rows[0];
    for (int i = 0; i < n; i++) {
        bool on = strcmp(cur, names[i]) == 0;
        snprintf(rows[i + 1], PF_UI_COLS + 1, "(%c) %.24s", on ? '*' : ' ', names[i]);
        items[i + 1] = rows[i + 1];
        if (on) {
            sel = i + 1;
        }
    }
    int cnt = n + 1;
    items[cnt++] = "\x02";
    items[cnt++] = "\x02" "Esc at boot skips it";
    int pick = list_menu("Auto start", items, cnt, &sel, " Enter: choose  Esc: back", NULL);
    if (pick >= 0 && pick <= n) {
        nvs_set("autostart", pick == 0 ? "" : names[pick - 1], 0);
        nvs_set("as_fail", NULL, 0);
    }
    free(names);
    free(rows);
}

void ui_autostart_boot(void)
{
    char name[32];
    ui_autostart_name(name, sizeof(name));
    uint8_t was_running = nvs_u8("as_run");
    if (was_running) {
        nvs_set("as_run", NULL, 0);
        uint8_t fails = ui_ctx()->crash.crashed ? nvs_u8("as_fail") + 1 : 0;
        nvs_set("as_fail", NULL, fails);
        if (fails >= 2 && name[0]) {
            nvs_set("autostart", "", 0);
            nvs_set("as_fail", NULL, 0);
            char l1[PF_UI_COLS + 1];
            snprintf(l1, sizeof(l1), "%.24s crashed", name);
            const char *l[] = {"Auto start turned off:", l1, "twice in a row.", "", "Settings > Auto start"};
            message("Auto start", l, 5, C_WARN);
            return;
        }
    }
    if (!name[0]) {
        return;
    }
    /* 2 s to skip */
    title("Auto start");
    clear_body();
    hint(" Esc: skip");
    pf_kbd_flush();
    for (int t = 20; t > 0; t--) {
        char l[PF_UI_COLS + 1];
        snprintf(l, sizeof(l), " Starting %.18s in %d...", name, (t + 9) / 10);
        pf_ui_line(ROW_FIRST + 2, C_FG, C_BG, l);
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(100)) && (k_back(&k) || k.key == PF_KEY_ESC)) {
            ESP_LOGI(TAG, "auto start skipped");
            return;
        }
    }
    char path[64];
    if (pf_app_find(name, path, sizeof(path)) == PF_APP_NONE) {
        char l1[PF_UI_COLS + 1];
        snprintf(l1, sizeof(l1), "%.28s", name);
        const char *l[] = {"Auto start app not found:", l1, "", "Settings > Auto start"};
        message("Auto start", l, 4, C_WARN);
        return;
    }
    nvs_set("as_run", NULL, 1);
    run_app(name);
    nvs_set("as_run", NULL, 0);
    nvs_set("as_fail", NULL, 0);
}
