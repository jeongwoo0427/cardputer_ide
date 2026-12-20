/*
 * Tools > Wi-Fi: scanner, channels, signal meter, ping, speed test, devices on the LAN.
 * Everything is allocated on open and freed on close. Only listening and the usual
 * client traffic: nothing here disturbs other networks.
 */
#include <math.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/inet.h"
#include "mdns.h"
#include "ping/ping_sock.h"
#include "pf_net.h"
#include "ui_priv.h"
#include "ui_tools.h"

static const char *TAG = "tools_net";

#define SCAN_MAX 40

static const char *auth_name(wifi_auth_mode_t a)
{
    switch (a) {
    case WIFI_AUTH_OPEN: return "Open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Ent";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_OWE: return "OWE";
    default: return "other";
    }
}

static int rssi_cmp(const void *a, const void *b)
{
    return ((const wifi_ap_record_t *)b)->rssi - ((const wifi_ap_record_t *)a)->rssi;
}

/* scan with a "Scanning..." line; NULL on error (message shown) */
static wifi_ap_record_t *scan(const char *ttl, int *n)
{
    title(ttl);
    clear_body();
    pf_ui_line(ROW_FIRST + 1, C_WARN, C_BG, " Scanning...");
    wifi_ap_record_t *r = calloc(SCAN_MAX, sizeof(*r));
    *n = r ? pf_net_scan_raw(r, SCAN_MAX) : -1;
    if (*n < 0) {
        free(r);
        const char *l[] = {"Scan failed", "", "Try again in a moment"};
        message(ttl, l, 3, C_ERR);
        return NULL;
    }
    qsort(r, *n, sizeof(*r), rssi_cmp);
    return r;
}

static void bars(char out[5], int rssi)
{
    int b = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : rssi >= -85 ? 1 : 0;
    for (int i = 0; i < 4; i++) {
        out[i] = i < b ? '|' : '.';
    }
    out[4] = '\0';
}

/* ---------- scanner ---------- */

static wifi_ap_record_t *s_detail;
static void fill_detail(char l[][PF_UI_COLS + 1], int *n)
{
    const wifi_ap_record_t *a = s_detail;
    int i = 0;
    snprintf(l[i++], PF_UI_COLS + 1, "%.28s", a->ssid[0] ? (const char *)a->ssid : "(hidden network)");
    snprintf(l[i++], PF_UI_COLS + 1, "BSSID %02X:%02X:%02X:%02X:%02X:%02X", a->bssid[0], a->bssid[1], a->bssid[2],
             a->bssid[3], a->bssid[4], a->bssid[5]);
    snprintf(l[i++], PF_UI_COLS + 1, "Signal %d dBm", a->rssi);
    snprintf(l[i++], PF_UI_COLS + 1, "Channel %d%s", a->primary,
             a->second == WIFI_SECOND_CHAN_ABOVE ? " (+40 MHz up)" : a->second == WIFI_SECOND_CHAN_BELOW ? " (+40 MHz down)" : "");
    snprintf(l[i++], PF_UI_COLS + 1, "Security %s", auth_name(a->authmode));
    snprintf(l[i++], PF_UI_COLS + 1, "Wi-Fi %s%s%s%s", a->phy_11b ? "b" : "", a->phy_11g ? "g" : "",
             a->phy_11n ? "n" : "", a->phy_11ax ? "ax" : "");
    if (a->country.cc[0]) {
        snprintf(l[i++], PF_UI_COLS + 1, "Country %.2s", a->country.cc);
    }
    snprintf(l[i++], PF_UI_COLS + 1, "WPS %s", a->wps ? "yes" : "no");
    *n = i;
}

static bool scan_key(const pf_key_t *k, int *sel, int *ret)
{
    if (k->key == 'r' || k->key == 'R') {
        *ret = -50;
        return true;
    }
    return false;
}

void tool_wifi_scan(void)
{
    int sel = 1;
    while (1) {
        int n;
        wifi_ap_record_t *r = scan("Wi-Fi scanner", &n);
        if (!r) {
            return;
        }
        char (*rows)[PF_UI_COLS + 1] = calloc(n + 1, sizeof(*rows));
        const char **items = calloc(n + 2, sizeof(char *));
        if (!rows || !items) {
            free(r);
            free(rows);
            free(items);
            return;
        }
        snprintf(rows[0], sizeof(rows[0]), "\x01%-17s ch  dBm", n == 1 ? "1 network" : "");
        if (n != 1) {
            char t[20];
            snprintf(t, sizeof(t), "%d networks", n);
            snprintf(rows[0], sizeof(rows[0]), "\x01%-17s ch  dBm", t);
        }
        items[0] = rows[0];
        for (int i = 0; i < n; i++) {
            char b[5];
            bars(b, r[i].rssi);
            snprintf(rows[i + 1], sizeof(rows[i + 1]), "%-16.16s%c %2d %4d", r[i].ssid[0] ? (char *)r[i].ssid : "(hidden)",
                     r[i].authmode == WIFI_AUTH_OPEN ? ' ' : '*', r[i].primary, r[i].rssi);
            items[i + 1] = rows[i + 1];
        }
        ui_list_key_hook(scan_key);
        int pick = list_menu("Wi-Fi scanner", items, n + 1, &sel, " Enter:details r:rescan Esc", NULL);
        if (pick > 0) {
            s_detail = &r[pick - 1];
            info_screen("Network", fill_detail);
        }
        free(rows);
        free(items);
        free(r);
        if (pick == -1) {
            return;
        }
    }
}

/* ---------- channels ---------- */

void tool_wifi_channels(void)
{
    while (1) {
        int n;
        wifi_ap_record_t *r = scan("Wi-Fi channels", &n);
        if (!r) {
            return;
        }
        int cnt[15] = {0}, best[15];
        for (int c = 0; c < 15; c++) {
            best[c] = -100;
        }
        for (int i = 0; i < n; i++) {
            int c = r[i].primary;
            if (c >= 1 && c <= 14) {
                cnt[c]++;
                best[c] = r[i].rssi > best[c] ? r[i].rssi : best[c];
            }
        }
        free(r);
        title("Wi-Fi channels");
        clear_body();
        hint(" Enter: scan again   Esc: back");
        const int top = 26, bottom = ROW_STATUS * PF_UI_ROW_H + 2, bw = 17;
        int maxc = 1;
        for (int c = 1; c <= 13; c++) {
            maxc = cnt[c] > maxc ? cnt[c] : maxc;
        }
        int quiet = 1;
        for (int c = 1; c <= 13; c++) {
            if (cnt[c] < cnt[quiet]) {
                quiet = c;
            }
            int h = cnt[c] * (bottom - top) / maxc;
            int x = 9 + (c - 1) * bw;
            /* colour by the strongest AP on it */
            uint16_t col = !cnt[c] ? C_TILE : best[c] >= -60 ? C_ERR : best[c] >= -75 ? C_WARN : C_OK;
            pf_ui_fill(x, top, bw - 3, bottom - top - h, C_BG);
            pf_ui_fill(x, bottom - h, bw - 3, h ? h : 1, col);
            char num[4];
            snprintf(num, sizeof(num), "%d", c);
            pf_ui_text_aa(x + (c < 10 ? 3 : -1), bottom + 1, &pf_font_s, c == 1 || c == 6 || c == 11 ? C_FG : C_DIM,
                          C_BG, num);
            if (cnt[c]) {
                snprintf(num, sizeof(num), "%d", cnt[c]);
                pf_ui_text_aa(x + 3, bottom - h - 12 > top - 12 ? bottom - h - 12 : top - 12, &pf_font_s, C_FG, C_BG, num);
            }
        }
        pf_ui_rowf(ROW_FIRST, C_DIM, C_BG, " %d APs. Fewest on ch %d", n, quiet);
        pf_kbd_flush();
        pf_key_t k;
        while (!pf_kbd_get(&k, portMAX_DELAY)) {
        }
        if (!k_enter(&k)) {
            return;
        }
    }
}

/* ---------- signal meter ---------- */

void tool_wifi_signal(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    if (st.mode != PF_NET_MODE_WIFI || st.state != PF_NET_CONNECTED) {
        const char *l[] = {"Not on a Wi-Fi network", "", "Network > Scan & join first"};
        message("Signal meter", l, 3, C_WARN);
        return;
    }
    enum { HN = 56 };
    int8_t *hist = calloc(HN, 1);
    if (!hist) {
        return;
    }
    int hn = 0;
    bool beep = false;
    tools_audio_t au = {0};
    title("Signal meter");
    clear_body();
    hint(" Enter: beep on/off   Esc: back");
    pf_ui_rowf(ROW_FIRST, C_DIM, C_BG, " %.27s", st.ssid);
    pf_kbd_flush();
    const int gx = 8, gy = 5 * PF_UI_ROW_H + 2, gh = 4 * PF_UI_ROW_H - 4, gw = PF_UI_W - 16;
    while (1) {
        wifi_ap_record_t ap;
        int rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : -100;
        memmove(hist, hist + 1, HN - 1);
        hist[HN - 1] = (int8_t)rssi;
        hn = hn < HN ? hn + 1 : HN;
        int q = rssi <= -100 ? 0 : rssi >= -50 ? 100 : 2 * (rssi + 100);
        uint16_t c = q >= 60 ? C_OK : q >= 35 ? C_WARN : C_ERR;
        char big[16];
        snprintf(big, sizeof(big), "%4d dBm ", rssi);
        pf_ui_text_aa(8, 2 * PF_UI_ROW_H, &pf_font_l, c, C_BG, big);
        snprintf(big, sizeof(big), "%3d%%", q);
        pf_ui_text_aa(170, 2 * PF_UI_ROW_H + 6, &pf_font_s, C_FG, C_BG, big);
        pf_ui_fill(gx, gy, gw, gh, C_TILE);
        int bw = gw / HN;
        for (int i = HN - hn; i < HN; i++) {
            int v = hist[i] < -100 ? -100 : hist[i] > -30 ? -30 : hist[i];
            int h = (v + 100) * (gh - 2) / 70 + 1;
            pf_ui_fill(gx + i * bw, gy + gh - h, bw > 1 ? bw - 1 : 1, h, c);
        }
        if (beep && au.ch) {
            tools_audio_tone(&au, 300 + q * 15, 40, 9000);    /* higher = stronger */
        }
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(beep ? 200 : 250))) {
            if (k_back(&k)) {
                break;
            }
            if (k_enter(&k)) {
                beep = !beep;
                if (beep && !au.ch && !tools_audio_open(&au, true, 16000, "Signal meter")) {
                    beep = false;
                    title("Signal meter");
                    clear_body();
                    hint(" Enter: beep on/off   Esc: back");
                } else if (!beep && au.ch) {
                    tools_audio_close(&au);
                }
                status(C_DIM, beep ? "Beep on (higher = stronger)" : "");
            }
        }
    }
    if (au.ch) {
        tools_audio_close(&au);
    }
    free(hist);
}

/* ---------- ping ---------- */

typedef struct {
    int sent, got, lost;
    uint32_t min, max, sum;
    int line;
    volatile bool done;
} ping_t;

static void on_ok(esp_ping_handle_t h, void *arg)
{
    ping_t *p = arg;
    uint32_t t;
    uint16_t seq;
    esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &t, sizeof(t));
    esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    p->got++;
    p->sum += t;
    p->min = p->got == 1 || t < p->min ? t : p->min;
    p->max = t > p->max ? t : p->max;
    pf_ui_rowf(ROW_FIRST + 1 + p->line % 5, C_FG, C_BG, " #%-3u reply  %lu ms", seq, (unsigned long)t);
    p->line++;
}

static void on_timeout(esp_ping_handle_t h, void *arg)
{
    ping_t *p = arg;
    uint16_t seq;
    esp_ping_get_profile(h, ESP_PING_PROF_SEQNO, &seq, sizeof(seq));
    p->lost++;
    pf_ui_rowf(ROW_FIRST + 1 + p->line % 5, C_ERR, C_BG, " #%-3u timeout", seq);
    p->line++;
}

static void on_end(esp_ping_handle_t h, void *arg)
{
    ((ping_t *)arg)->done = true;
}

void tool_wifi_ping(void)
{
    static char host[64] = "";
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    pf_net_status_t st;
    pf_net_get_status(&st);
    bool on_wifi = st.mode == PF_NET_MODE_WIFI && st.state == PF_NET_CONNECTED && sta &&
                   esp_netif_get_ip_info(sta, &ip) == ESP_OK;
    if (!on_wifi) {
        const char *l[] = {"Not on a Wi-Fi network", "", "Network > Scan & join first"};
        message("Ping", l, 3, C_WARN);
        return;
    }
    if (!host[0]) {
        snprintf(host, sizeof(host), IPSTR, IP2STR(&ip.gw));       /* the router */
    }
    if (!text_input("Ping", "Address or name (router first)", host, sizeof(host), false) || !host[0]) {
        return;
    }
    title("Ping");
    clear_body();
    pf_ui_rowf(ROW_FIRST, C_DIM, C_BG, " %.28s", host);
    status(C_WARN, "Looking up the name...");
    struct addrinfo hints = {.ai_family = AF_INET}, *res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        const char *l[] = {"Name not found:", host};
        message("Ping", l, 2, C_ERR);
        return;
    }
    ip_addr_t target = {0};
    struct in_addr a4 = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    inet_addr_to_ip4addr(ip_2_ip4(&target), &a4);
    target.type = IPADDR_TYPE_V4;
    freeaddrinfo(res);

    ping_t p = {0};
    esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
    cfg.target_addr = target;
    cfg.count = 10;
    cfg.interval_ms = 500;
    cfg.timeout_ms = 1000;
    cfg.task_stack_size = 3072;
    esp_ping_callbacks_t cb = {.cb_args = &p, .on_ping_success = on_ok, .on_ping_timeout = on_timeout,
                               .on_ping_end = on_end};
    esp_ping_handle_t h;
    if (esp_ping_new_session(&cfg, &cb, &h) != ESP_OK) {
        const char *l[] = {"Could not start ping"};
        message("Ping", l, 1, C_ERR);
        return;
    }
    char ipstr[16];
    snprintf(ipstr, sizeof(ipstr), "%s", ip4addr_ntoa(ip_2_ip4(&target)));
    status(C_DIM, ipstr);
    hint(" Esc: stop");
    pf_kbd_flush();
    esp_ping_start(h);
    while (!p.done) {
        pf_key_t k;
        if (pf_kbd_get(&k, pdMS_TO_TICKS(100)) && k_back(&k)) {
            break;
        }
    }
    esp_ping_stop(h);
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_ping_delete_session(h);
    int sent = p.got + p.lost;
    if (p.got) {
        pf_ui_rowf(ROW_FIRST + 7, C_OK, C_BG, " %lu/%lu/%lu ms  lost %d%%", (unsigned long)p.min,
                   (unsigned long)(p.sum / p.got), (unsigned long)p.max, sent ? p.lost * 100 / sent : 0);
        status(C_DIM, " min / avg / max");
    } else {
        pf_ui_rowf(ROW_FIRST + 7, C_ERR, C_BG, " No replies (%d sent)", sent);
    }
    hint(" any key: back");
    pf_kbd_flush();
    pf_key_t k;
    while (!pf_kbd_get(&k, portMAX_DELAY)) {
    }
}

/* ---------- speed test: download over HTTPS for up to 10 s ---------- */

#define SPEED_URL "https://jeongwoo0427.github.io/cardputer_ide/latest/cardputer_ide.bin"

void tool_wifi_speed(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    if (st.mode != PF_NET_MODE_WIFI || st.state != PF_NET_CONNECTED) {
        const char *l[] = {"Not on a Wi-Fi network", "", "Network > Scan & join first"};
        message("Speed test", l, 3, C_WARN);
        return;
    }
    title("Speed test");
    clear_body();
    hint(" Esc: stop");
    pf_ui_line(ROW_FIRST, C_DIM, C_BG, " Download from GitHub Pages");
    status(C_WARN, "Connecting...");
    esp_http_client_config_t c = {.url = SPEED_URL, .crt_bundle_attach = esp_crt_bundle_attach,
                                  .timeout_ms = 8000, .buffer_size = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&c);
    char *buf = malloc(4096);
    if (!h || !buf || esp_http_client_open(h, 0) != ESP_OK) {
        if (h) {
            esp_http_client_cleanup(h);
        }
        free(buf);
        const char *l[] = {"Could not connect", "", "Is there internet on", "this network?"};
        message("Speed test", l, 4, C_ERR);
        return;
    }
    int64_t len = esp_http_client_fetch_headers(h);
    int64_t t0 = esp_timer_get_time(), last = t0;
    uint32_t got = 0, got_last = 0;
    float best = 0, now_mbps = 0;
    pf_kbd_flush();
    status(C_DIM, "");
    while (1) {
        int r = esp_http_client_read(h, buf, 4096);
        if (r <= 0) {
            break;
        }
        got += r;
        int64_t t = esp_timer_get_time();
        if (t - last >= 500000) {
            now_mbps = (got - got_last) * 8.0f / (t - last);
            best = now_mbps > best ? now_mbps : best;
            got_last = got;
            last = t;
            char l[24];
            snprintf(l, sizeof(l), "%5.2f Mbps ", now_mbps);
            pf_ui_text_aa(8, 2 * PF_UI_ROW_H + 4, &pf_font_l, C_OK, C_BG, l);
            pf_ui_rowf(ROW_FIRST + 4, C_FG, C_BG, " %lu KB  of %lld KB", (unsigned long)(got / 1024),
                       (long long)(len > 0 ? len / 1024 : 0));
            int pct = (int)((t - t0) / 100000);
            pf_ui_fill(8, 6 * PF_UI_ROW_H + 2, (PF_UI_W - 16) * (pct > 100 ? 100 : pct) / 100, 6, C_INFO);
            pf_key_t k;
            if (pf_kbd_get(&k, 0) && k_back(&k)) {
                break;
            }
        }
        if (t - t0 > 10000000) {
            break;
        }
    }
    int64_t dt = esp_timer_get_time() - t0;
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    free(buf);
    float avg = dt > 0 ? got * 8.0f / dt : 0;
    pf_ui_rowf(ROW_FIRST + 6, C_OK, C_BG, " Average %.2f Mbps (best %.2f)", avg, best);
    pf_ui_rowf(ROW_FIRST + 7, C_DIM, C_BG, " %lu KB in %.1f s", (unsigned long)(got / 1024), dt / 1e6);
    hint(" any key: back");
    pf_kbd_flush();
    pf_key_t k;
    while (!pf_kbd_get(&k, portMAX_DELAY)) {
    }
}

/* ---------- devices on the LAN (mDNS) ---------- */

typedef struct {
    char host[24];
    char what[20];
    esp_ip4_addr_t ip;
} lan_dev_t;

#define LAN_MAX 24
static lan_dev_t *s_lan;
static int s_lan_n;

static void lan_fill(char l[][PF_UI_COLS + 1], int *n)
{
    int i = 0;
    if (!s_lan_n) {
        snprintf(l[i++], PF_UI_COLS + 1, "Nothing answered.");
        snprintf(l[i++], PF_UI_COLS + 1, "(only mDNS devices show up)");
    }
    for (int k = 0; k < s_lan_n && i < INFO_MAX - 1; k++) {
        snprintf(l[i++], PF_UI_COLS + 1, "%.28s", s_lan[k].host);
        snprintf(l[i++], PF_UI_COLS + 1, "  " IPSTR " %.12s", IP2STR(&s_lan[k].ip), s_lan[k].what);
    }
    *n = i;
}

void tool_wifi_lan(void)
{
    pf_net_status_t st;
    pf_net_get_status(&st);
    if (st.mode != PF_NET_MODE_WIFI || st.state != PF_NET_CONNECTED) {
        const char *l[] = {"Not on a Wi-Fi network", "", "Network > Scan & join first"};
        message("LAN devices", l, 3, C_WARN);
        return;
    }
    static const char *const svc[][2] = {
        {"_http", "web"}, {"_workstation", "computer"}, {"_device-info", "device"}, {"_airplay", "AirPlay"},
        {"_googlecast", "Chromecast"}, {"_ipp", "printer"}, {"_printer", "printer"}, {"_smb", "file share"},
        {"_ssh", "SSH"}, {"_hap", "HomeKit"}, {"_esphomelib", "ESPHome"}, {"_arduino", "Arduino"},
        {"_spotify-connect", "Spotify"}, {"_raop", "speaker"},
    };
    const int ns = sizeof(svc) / sizeof(svc[0]);
    bool own = !pf_net_services_on();          /* WebIDE is off here: run mDNS just for this */
    if (own && mdns_init() != ESP_OK) {
        const char *l[] = {"Could not start mDNS"};
        message("LAN devices", l, 1, C_ERR);
        return;
    }
    s_lan = calloc(LAN_MAX, sizeof(lan_dev_t));
    s_lan_n = 0;
    title("LAN devices");
    clear_body();
    hint(" Esc: stop");
    pf_kbd_flush();
    for (int i = 0; i < ns && s_lan; i++) {
        pf_ui_rowf(ROW_FIRST + 1, C_WARN, C_BG, " Asking for %s... (%d/%d)", svc[i][1], i + 1, ns);
        pf_ui_rowf(ROW_FIRST + 3, C_DIM, C_BG, " Found %d", s_lan_n);
        mdns_result_t *res = NULL;
        if (mdns_query_ptr(svc[i][0], "_tcp", 1200, 16, &res) == ESP_OK) {
            for (mdns_result_t *r = res; r; r = r->next) {
                if (!r->hostname || !r->addr || s_lan_n >= LAN_MAX) {
                    continue;
                }
                bool dup = false;
                for (int k = 0; k < s_lan_n; k++) {
                    dup |= strcmp(s_lan[k].host, r->hostname) == 0;
                }
                if (dup) {
                    continue;
                }
                lan_dev_t *d = &s_lan[s_lan_n++];
                strlcpy(d->host, r->hostname, sizeof(d->host));
                strlcpy(d->what, svc[i][1], sizeof(d->what));
                for (mdns_ip_addr_t *a = r->addr; a; a = a->next) {
                    if (a->addr.type == ESP_IPADDR_TYPE_V4) {
                        d->ip = a->addr.u_addr.ip4;
                        break;
                    }
                }
            }
            mdns_query_results_free(res);
        }
        pf_key_t k;
        if (pf_kbd_get(&k, 0) && k_back(&k)) {
            break;
        }
    }
    if (own) {
        mdns_free();
    }
    if (s_lan) {
        char ttl[PF_UI_COLS + 1];
        snprintf(ttl, sizeof(ttl), "LAN: %d found", s_lan_n);
        info_screen(ttl, lan_fill);
    }
    free(s_lan);
    s_lan = NULL;
    ESP_LOGI(TAG, "lan scan done");
}
