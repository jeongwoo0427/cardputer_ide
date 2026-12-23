/*
 * Wi-Fi: saved networks + auto-connect, on-demand hotspot, mDNS, HTTP API.
 *
 * Settings live in NVS, namespace "cide" only. The NVS partition belongs to
 * M5Launcher and other firmwares as well, so it is never erased here: if it
 * cannot be opened, settings work for this boot only (status.nvs_ok=false).
 * The Wi-Fi driver itself keeps nothing in NVS (CONFIG_ESP_WIFI_NVS_ENABLED=n).
 *
 * NVS keys ("cide"):
 *   wn        u8   number of saved networks (0..PF_NET_MAX_SAVED)
 *   ws<i>     str  ssid, most recently used first
 *   wp<i>     str  password
 *   host      str  mDNS name
 *   webpass   str  web password, salted hash (pf_auth.c)
 *   token     str  (P2-P5) old API token, turned into webpass once
 *   ap_pass   str  hotspot password (random, kept so the QR code stays valid)
 *   net_mode  u8   pf_net_mode_t: 0 off, 1 Wi-Fi (default); the hotspot is only for WebIDE mode
 *                  and is never saved (an old saved 2 reads as Off)
 *   (ap_auto  u8   before 0.9.11: auto hotspot; ignored now)
 *
 * One task (net_task) owns connecting. The UI and HTTP side only post
 * requests (join, rescan) and read the status snapshot.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif_sntp.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "mdns.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pf_board.h"
#include "pf_runner.h"
#include "pf_net.h"
#include "pf_net_priv.h"

static const char *TAG = "pf_net";
static const char *NS = "cide";

#define BIT_GOT_IP  BIT0
#define BIT_DISC    BIT1
#define BIT_CMD     BIT2

#define CONNECT_TIMEOUT_MS 15000

typedef struct {
    char ssid[33];
    char pass[65];
} cred_t;

static pf_net_status_t s_st;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static EventGroupHandle_t s_ev;
static SemaphoreHandle_t s_radio;     /* scan and connect attempts exclude each other */
static esp_netif_t *s_sta, *s_ap;
static esp_netif_t *s_extra_nif;   /* USB network: mDNS is driven by hand there */
static bool s_started, s_services;
static volatile bool s_want_services;   /* WebIDE mode: HTTP + mDNS run only while it is on */
static pf_net_mode_t s_saved_mode = PF_NET_MODE_WIFI;   /* Wi-Fi or Off (the hotspot is never saved) */
static wifi_mode_t s_radio_mode = WIFI_MODE_NULL;   /* NULL = radio stopped; owned under s_radio */
static int s_ps = -1;                 /* current wifi_ps_type_t */
static volatile bool s_low_power;     /* screen off: modem power save */
static volatile bool s_hold;          /* pf_net_radio_hold: radio on, no scans, channel fixed */

static cred_t s_saved[PF_NET_MAX_SAVED];
static int s_nsaved;

/* pending join request (guarded by s_mux) */
static cred_t s_join;
static uint32_t s_join_req, s_join_taken;

static char s_legacy_token[65];   /* P2-P5 API token: becomes the web password */

/* ---------- status ---------- */

/* Spinlock with interrupts off: only copy plain data inside, never call
 * the Wi-Fi driver, NVS, logging or anything else that can block. */
#define LOCK()   portENTER_CRITICAL(&s_mux)
#define UNLOCK() portEXIT_CRITICAL(&s_mux)

void pf_net_get_status(pf_net_status_t *out)
{
    LOCK();
    *out = s_st;
    out->saved_count = s_nsaved;
    UNLOCK();
}

static void set_state(pf_net_state_t st, const char *ssid)
{
    LOCK();
    s_st.state = st;
    if (ssid) {
        strlcpy(s_st.ssid, ssid, sizeof(s_st.ssid));
    }
    if (st != PF_NET_CONNECTED) {
        s_st.ip[0] = '\0';
        s_st.rssi = 0;
    }
    UNLOCK();
}

const char *pf_net_reason_str(int r)
{
    switch (r) {
    case 0:                                         return "";
    case WIFI_REASON_AUTH_EXPIRE:                   return "auth expired";
    case WIFI_REASON_ASSOC_LEAVE:                   return "left network";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:             return "wrong password?";
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_AUTH_FAIL:                     return "wrong password";
    case WIFI_REASON_NO_AP_FOUND:                   return "network not found";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: return "security not supported";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD: return "signal too weak";
    case WIFI_REASON_ASSOC_FAIL:                    return "association failed";
    case WIFI_REASON_CONNECTION_FAIL:               return "connection failed";
    case WIFI_REASON_BEACON_TIMEOUT:                return "signal lost";
    case 1:                                         return "timeout (no IP)";
    default:                                        return "disconnected";
    }
}

static bool reason_is_password(int r)
{
    return r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_MIC_FAILURE ||
           r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || r == WIFI_REASON_HANDSHAKE_TIMEOUT;
}

/* ---------- settings (NVS "cide") ---------- */

/* 0.9.2 renamed the NVS namespace "cpx" -> "cide": copy every key once.
 * The old namespace is left as it was (a downgrade still finds its settings). */
static void nvs_migrate(void)
{
    nvs_handle_t dst;
    if (nvs_open(NS, NVS_READWRITE, &dst) != ESP_OK) {
        return;
    }
    int8_t done = 0;
    if (nvs_get_i8(dst, "_migrated", &done) == ESP_OK && done) {
        nvs_close(dst);
        return;
    }
    nvs_handle_t src;
    int copied = 0;
    if (nvs_open("cpx", NVS_READONLY, &src) == ESP_OK) {
        nvs_iterator_t it = NULL;
        esp_err_t e = nvs_entry_find(NVS_DEFAULT_PART_NAME, "cpx", NVS_TYPE_ANY, &it);
        while (e == ESP_OK) {
            nvs_entry_info_t in;
            nvs_entry_info(it, &in);
            switch (in.type) {
            case NVS_TYPE_I8: { int8_t v; if (nvs_get_i8(src, in.key, &v) == ESP_OK) { nvs_set_i8(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_U8: { uint8_t v; if (nvs_get_u8(src, in.key, &v) == ESP_OK) { nvs_set_u8(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_I16: { int16_t v; if (nvs_get_i16(src, in.key, &v) == ESP_OK) { nvs_set_i16(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_U16: { uint16_t v; if (nvs_get_u16(src, in.key, &v) == ESP_OK) { nvs_set_u16(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_I32: { int32_t v; if (nvs_get_i32(src, in.key, &v) == ESP_OK) { nvs_set_i32(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_U32: { uint32_t v; if (nvs_get_u32(src, in.key, &v) == ESP_OK) { nvs_set_u32(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_I64: { int64_t v; if (nvs_get_i64(src, in.key, &v) == ESP_OK) { nvs_set_i64(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_U64: { uint64_t v; if (nvs_get_u64(src, in.key, &v) == ESP_OK) { nvs_set_u64(dst, in.key, v); copied++; } break; }
            case NVS_TYPE_STR: {
                size_t n = 0;
                if (nvs_get_str(src, in.key, NULL, &n) == ESP_OK) {
                    char *v = malloc(n);
                    if (v && nvs_get_str(src, in.key, v, &n) == ESP_OK) { nvs_set_str(dst, in.key, v); copied++; }
                    free(v);
                }
                break;
            }
            case NVS_TYPE_BLOB: {
                size_t n = 0;
                if (nvs_get_blob(src, in.key, NULL, &n) == ESP_OK) {
                    void *v = malloc(n ? n : 1);
                    if (v && nvs_get_blob(src, in.key, v, &n) == ESP_OK) { nvs_set_blob(dst, in.key, v, n); copied++; }
                    free(v);
                }
                break;
            }
            default: break;
            }
            e = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        nvs_close(src);
    }
    nvs_set_i8(dst, "_migrated", 1);
    nvs_commit(dst);
    nvs_close(dst);
    if (copied) {
        ESP_LOGW(TAG, "settings moved from NVS \"cpx\" to \"%s\" (%d keys)", NS, copied);
    }
}

static void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;   /* namespace not created yet: defaults */
    }
    uint8_t n = 0, mode = PF_NET_MODE_WIFI;
    nvs_get_u8(h, "wn", &n);
    for (int i = 0; i < n && i < PF_NET_MAX_SAVED; i++) {
        char key[8];
        size_t len = sizeof(s_saved[0].ssid);
        snprintf(key, sizeof(key), "ws%d", i);
        if (nvs_get_str(h, key, s_saved[s_nsaved].ssid, &len) != ESP_OK) {
            continue;
        }
        len = sizeof(s_saved[0].pass);
        snprintf(key, sizeof(key), "wp%d", i);
        if (nvs_get_str(h, key, s_saved[s_nsaved].pass, &len) != ESP_OK) {
            s_saved[s_nsaved].pass[0] = '\0';
        }
        s_nsaved++;
    }
    size_t len = sizeof(s_st.host);
    nvs_get_str(h, "host", s_st.host, &len);
    if (strcmp(s_st.host, "cardputer") == 0) {     /* the old default (wifi.txt example) */
        strlcpy(s_st.host, PF_NET_DEFAULT_HOST, sizeof(s_st.host));
    }
    len = sizeof(s_legacy_token);
    nvs_get_str(h, "token", s_legacy_token, &len);
    len = sizeof(s_st.ap_pass);
    nvs_get_str(h, "ap_pass", s_st.ap_pass, &len);
    nvs_get_u8(h, "net_mode", &mode);
    s_st.mode = mode == PF_NET_MODE_OFF ? PF_NET_MODE_OFF : mode == PF_NET_MODE_HOTSPOT ? PF_NET_MODE_OFF : PF_NET_MODE_WIFI;
    s_saved_mode = s_st.mode;
    nvs_close(h);
}

static esp_err_t nvs_put_str(const char *key, const char *val)
{
    if (!s_st.nvs_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, key, val);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs write %s: %s", key, esp_err_to_name(err));
    }
    return err;
}

static esp_err_t nvs_put_u8(const char *key, uint8_t val)
{
    if (!s_st.nvs_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, key, val);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}

/* Write the whole saved list. Caller holds no lock (s_saved is only changed
 * from net_task and pf_net_forget, which are serialized by s_radio). */
static esp_err_t nvs_save_list(void)
{
    if (!s_st.nvs_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs open: %s", esp_err_to_name(err));
        return err;
    }
    for (int i = 0; i < PF_NET_MAX_SAVED && err == ESP_OK; i++) {
        char ks[8], kp[8];
        snprintf(ks, sizeof(ks), "ws%d", i);
        snprintf(kp, sizeof(kp), "wp%d", i);
        if (i < s_nsaved) {
            err = nvs_set_str(h, ks, s_saved[i].ssid);
            if (err == ESP_OK) {
                err = nvs_set_str(h, kp, s_saved[i].pass);
            }
        } else {
            nvs_erase_key(h, ks);   /* ESP_ERR_NVS_NOT_FOUND is fine */
            nvs_erase_key(h, kp);
        }
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(h, "wn", (uint8_t)s_nsaved);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs save: %s", esp_err_to_name(err));
    }
    return err;
}

static int saved_index(const char *ssid)
{
    for (int i = 0; i < s_nsaved; i++) {
        if (strcmp(s_saved[i].ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

/* Move/insert at the front (most recently used). */
static void remember(const char *ssid, const char *pass)
{
    int i = saved_index(ssid);
    if (i == 0 && strcmp(s_saved[0].pass, pass) == 0) {
        return;   /* already first, unchanged: no flash write */
    }
    cred_t c;
    strlcpy(c.ssid, ssid, sizeof(c.ssid));
    strlcpy(c.pass, pass, sizeof(c.pass));
    LOCK();
    if (i < 0) {
        i = s_nsaved < PF_NET_MAX_SAVED ? s_nsaved++ : PF_NET_MAX_SAVED - 1;  /* drop the oldest */
    }
    memmove(&s_saved[1], &s_saved[0], i * sizeof(cred_t));
    s_saved[0] = c;
    UNLOCK();
    nvs_save_list();
    ESP_LOGI(TAG, "saved network '%s' (%d saved)", ssid, s_nsaved);
}

int pf_net_saved(char ssids[][33], int max)
{
    int n = 0;
    LOCK();
    for (; n < s_nsaved && n < max; n++) {
        strlcpy(ssids[n], s_saved[n].ssid, 33);
    }
    UNLOCK();
    return n;
}

bool pf_net_is_saved(const char *ssid)
{
    LOCK();
    bool yes = saved_index(ssid) >= 0;
    UNLOCK();
    return yes;
}

esp_err_t pf_net_forget(const char *ssid)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(s_radio, portMAX_DELAY);
    int i = saved_index(ssid);
    if (i >= 0) {
        LOCK();
        memmove(&s_saved[i], &s_saved[i + 1], (s_nsaved - i - 1) * sizeof(cred_t));
        s_nsaved--;
        memset(&s_saved[s_nsaved], 0, sizeof(cred_t));
        UNLOCK();
        nvs_save_list();
        ESP_LOGI(TAG, "forgot '%s'", ssid);
    }
    bool current = s_st.state == PF_NET_CONNECTED && strcmp(s_st.ssid, ssid) == 0;
    xSemaphoreGive(s_radio);
    if (current) {
        esp_wifi_disconnect();   /* net_task picks another saved network */
    }
    return i >= 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

/* Old SD file -> NVS, once. The file is renamed afterwards so a network
 * forgotten on the device does not come back at the next boot. */
static void import_sd_file(void)
{
    FILE *f = fopen(PF_NET_CONFIG_PATH, "r");
    if (!f) {
        return;
    }
    char line[128], ssid[33] = "", pass[65] = "", host[32] = "", token[65] = "";
    bool has_token = false;
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) {
            line[--n] = '\0';
        }
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) {
            continue;
        }
        *eq = '\0';
        const char *key = line, *val = eq + 1;
        if (strcmp(key, "ssid") == 0) {
            strlcpy(ssid, val, sizeof(ssid));
        } else if (strcmp(key, "password") == 0) {
            strlcpy(pass, val, sizeof(pass));
        } else if (strcmp(key, "host") == 0) {
            strlcpy(host, val, sizeof(host));
        } else if (strcmp(key, "token") == 0) {
            strlcpy(token, val, sizeof(token));
            has_token = true;
        }
    }
    fclose(f);
    ESP_LOGI(TAG, "importing %s (ssid '%s')", PF_NET_CONFIG_PATH, ssid);
    if (ssid[0]) {
        remember(ssid, pass);
    }
    if (host[0]) {
        strlcpy(s_st.host, host, sizeof(s_st.host));
        nvs_put_str("host", host);
    }
    if (has_token) {
        strlcpy(s_legacy_token, token, sizeof(s_legacy_token));
    }
    if (s_st.nvs_ok) {
        remove(PF_NET_CONFIG_PATH ".imported");
        if (rename(PF_NET_CONFIG_PATH, PF_NET_CONFIG_PATH ".imported") == 0) {
            ESP_LOGI(TAG, "renamed to wifi.txt.imported (settings are in NVS now)");
        }
    }
}

/* ---------- services: mDNS + HTTP (+ DNS while the hotspot is on) ---------- */

static SemaphoreHandle_t s_svc_mu;
static void start_services(void)
{
    if (!s_want_services) {
        return;                        /* WebIDE mode is off */
    }
    if (s_svc_mu) {
        xSemaphoreTake(s_svc_mu, portMAX_DELAY);
    }
    if (s_services || !s_want_services) {
        if (s_svc_mu) {
            xSemaphoreGive(s_svc_mu);
        }
        return;
    }
    s_services = true;
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(s_st.host);
        mdns_instance_name_set("CardputerIDE");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
        ESP_LOGI(TAG, "mDNS: http://%s.local", s_st.host);
    } else {
        ESP_LOGE(TAG, "mDNS init failed");
    }
    if (s_extra_nif) {                 /* USB network */
        esp_err_t err = mdns_register_netif(s_extra_nif);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "mDNS on extra interface: %s", esp_err_to_name(err));
        } else {
            mdns_netif_action(s_extra_nif, MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4 |
                                           MDNS_EVENT_ENABLE_IP6 | MDNS_EVENT_ANNOUNCE_IP6);
        }
    }
    if (pf_http_start() != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server failed to start");
    }
    if (s_svc_mu) {
        xSemaphoreGive(s_svc_mu);
    }
}

static void stop_services(void)
{
    if (s_svc_mu) {
        xSemaphoreTake(s_svc_mu, portMAX_DELAY);
    }
    if (s_services) {
        pf_http_stop();
        mdns_free();
        s_services = false;
        ESP_LOGI(TAG, "WebIDE services stopped");
    }
    if (s_svc_mu) {
        xSemaphoreGive(s_svc_mu);
    }
}

void pf_net_set_services(bool on)
{
    s_want_services = on;
    if (!on) {
        stop_services();
        return;
    }
    LOCK();
    bool up = (s_st.mode == PF_NET_MODE_WIFI && s_st.state == PF_NET_CONNECTED) || s_st.ap_on;
    UNLOCK();
    if (up || s_extra_nif) {
        start_services();
    }
}

bool pf_net_services_on(void) { return s_services; }

void pf_net_set_low_power(bool on)
{
    if (on == s_low_power) {
        return;
    }
    s_low_power = on;
    ESP_LOGI(TAG, "Wi-Fi power save %s", on ? "on (screen off)" : "off");
    if (s_ev) {
        xEventGroupSetBits(s_ev, BIT_CMD);       /* net_task applies it */
    }
}

pf_net_mode_t pf_net_saved_mode(void) { return s_saved_mode; }

void pf_net_add_interface(esp_netif_t *nif)
{
    s_extra_nif = nif;
    if (s_services) {
        if (mdns_register_netif(nif) != ESP_OK) {
            ESP_LOGE(TAG, "mDNS on extra interface failed");
        }
    }
    pf_net_interface_up(nif);
    start_services();                  /* only if WebIDE mode is on */
}

void pf_net_interface_up(esp_netif_t *nif)
{
    if (s_services) {
        mdns_netif_action(nif, MDNS_EVENT_ENABLE_IP4 | MDNS_EVENT_ANNOUNCE_IP4);
    }
    esp_netif_create_ip6_linklocal(nif);     /* mDNS answers AAAA once it is valid (IP_EVENT_GOT_IP6) */
}

/* ---------- hotspot ---------- */

static void ap_prepare(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_st.ap_ssid, sizeof(s_st.ap_ssid), "CardputerIDE-%02X%02X", mac[4], mac[5]);
    if (strlen(s_st.ap_pass) < 8) {
        static const char cs[] = "abcdefghjkmnpqrstuvwxyz23456789";
        for (int i = 0; i < 8; i++) {
            s_st.ap_pass[i] = cs[esp_random() % (sizeof(cs) - 1)];
        }
        s_st.ap_pass[8] = '\0';
        nvs_put_str("ap_pass", s_st.ap_pass);
    }

    /* Hand out our own address as the DNS server, so every name resolves to
     * us (captive portal) while a phone is on the hotspot. */
    esp_netif_ip_info_t ip;
    esp_netif_get_ip_info(s_ap, &ip);
    esp_netif_dhcps_stop(s_ap);
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = ip.ip.addr;
    uint8_t offer = 0x02;   /* OFFER_DNS */
    esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
    esp_netif_set_dns_info(s_ap, ESP_NETIF_DNS_MAIN, &dns);
    esp_netif_dhcps_start(s_ap);
}

/* Modem power save: off while the screen is on (fast replies; 0.9.11 crashed with
 * it on, though the cause turned out to be a stat() with interrupts off). On while
 * the screen is off, unless WebIDE runs: the radio then naps between beacons. */
static void apply_ps(void)
{
    if (s_radio_mode == WIFI_MODE_NULL) {
        return;
    }
    int want = s_low_power && !s_services && !s_hold ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE;
    if (want != s_ps && esp_wifi_set_ps((wifi_ps_type_t)want) == ESP_OK) {
        s_ps = want;
    }
}

/* The Wi-Fi driver (its task and buffers, about 30 KB) is loaded only while it can be
 * used: Network = Off unloads it (wifi_release), and anything that starts the radio
 * loads it again first (wifi_load). Wi-Fi mode keeps it loaded, also while the radio
 * naps between searches, so memory isn't freed and taken again every cycle. */
static bool s_wifi_loaded;

static esp_err_t wifi_load(void)
{
    if (s_wifi_loaded) {
        return ESP_OK;
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init);
    if (err == ESP_OK) {
        esp_wifi_set_storage(WIFI_STORAGE_RAM);
        s_wifi_loaded = true;
        ESP_LOGI(TAG, "Wi-Fi driver loaded");
    } else {
        ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
    }
    return err;
}

/* caller holds s_radio; only with the radio stopped */
static void wifi_release(void)
{
    if (!s_wifi_loaded || s_radio_mode != WIFI_MODE_NULL) {
        return;
    }
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (esp_wifi_deinit() == ESP_OK) {
        s_wifi_loaded = false;
        ESP_LOGI(TAG, "Wi-Fi driver unloaded (%d B freed)",
                 (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) - (int)before);
    }
}

/* caller holds s_radio. WIFI_MODE_NULL stops the radio. */
static esp_err_t radio_locked(wifi_mode_t m)
{
    if (m == s_radio_mode || (m == WIFI_MODE_NULL && s_hold)) {
        return ESP_OK;              /* held (ESP-NOW): it stays on */
    }
    esp_err_t err;
    if (m == WIFI_MODE_NULL) {
        err = esp_wifi_stop();
    } else if ((err = wifi_load()) != ESP_OK) {
        /* reported by wifi_load */
    } else {
        err = esp_wifi_set_mode(m);
        if (err == ESP_OK && s_radio_mode == WIFI_MODE_NULL) {
            err = esp_wifi_start();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "radio -> %d: %s", m, esp_err_to_name(err));
        return err;
    }
    s_radio_mode = m;
    s_ps = -1;
    apply_ps();
    ESP_LOGI(TAG, "radio %s", m == WIFI_MODE_NULL ? "off" : m == WIFI_MODE_APSTA ? "hotspot" : "Wi-Fi");
    return ESP_OK;
}

static void radio(wifi_mode_t m)
{
    xSemaphoreTake(s_radio, portMAX_DELAY);
    radio_locked(m);
    xSemaphoreGive(s_radio);
}

/* net_task only. The hotspot runs as AP+STA so phones on it can still scan and join a router. */
static void hotspot(bool on)
{
    if (on == s_st.ap_on) {
        return;
    }
    xSemaphoreTake(s_radio, portMAX_DELAY);
    esp_err_t err;
    if (on) {
        if (s_st.state == PF_NET_CONNECTED || s_st.state == PF_NET_CONNECTING) {
            esp_wifi_disconnect();
        }
        wifi_config_t ac = {0};
        strlcpy((char *)ac.ap.ssid, s_st.ap_ssid, sizeof(ac.ap.ssid));
        ac.ap.ssid_len = strlen(s_st.ap_ssid);
        strlcpy((char *)ac.ap.password, s_st.ap_pass, sizeof(ac.ap.password));
        ac.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ac.ap.channel = 1;
        ac.ap.max_connection = 4;
        err = radio_locked(WIFI_MODE_APSTA);
        if (err == ESP_OK) {
            err = esp_wifi_set_config(WIFI_IF_AP, &ac);
        }
    } else {
        err = radio_locked(s_st.mode == PF_NET_MODE_WIFI ? WIFI_MODE_STA : WIFI_MODE_NULL);
    }
    xSemaphoreGive(s_radio);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "hotspot %s: %s", on ? "on" : "off", esp_err_to_name(err));
        return;
    }
    if (on) {
        pf_dns_start();
        start_services();
    }
    LOCK();
    s_st.ap_on = on;
    s_st.ap_clients = 0;
    s_st.ap_off_in = on ? PF_NET_HOTSPOT_IDLE_S : 0;
    UNLOCK();
    ESP_LOGI(TAG, "hotspot %s: %s", on ? "on" : "off", s_st.ap_ssid);
}

esp_err_t pf_net_set_host(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    if (n < 1 || n > 31 || name[0] == '-' || name[n - 1] == '-') {
        return ESP_ERR_INVALID_ARG;
    }
    char h[32];
    for (size_t i = 0; i <= n; i++) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        if (i < n && !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return ESP_ERR_INVALID_ARG;
        }
        h[i] = c;
    }
    LOCK();
    strlcpy(s_st.host, h, sizeof(s_st.host));
    UNLOCK();
    if (s_sta) {
        esp_netif_set_hostname(s_sta, h);
    }
    if (s_services) {
        mdns_hostname_set(h);
    }
    ESP_LOGI(TAG, "name: http://%s.local", h);
    return nvs_put_str("host", h);
}

const char *pf_net_mode_name(pf_net_mode_t m)
{
    return m == PF_NET_MODE_OFF ? "off" : m == PF_NET_MODE_HOTSPOT ? "hotspot" : "wifi";
}

esp_err_t pf_net_set_mode(pf_net_mode_t m)
{
    if (m > PF_NET_MODE_HOTSPOT) {
        return ESP_ERR_INVALID_ARG;
    }
    LOCK();
    bool same = s_st.mode == m;
    s_st.mode = m;
    UNLOCK();
    if (!same) {
        ESP_LOGI(TAG, "mode: %s", pf_net_mode_name(m));
    }
    if (s_ev) {
        xEventGroupSetBits(s_ev, BIT_CMD);   /* net_task applies it */
    }
    if (m == PF_NET_MODE_HOTSPOT) {
        return ESP_OK;                     /* WebIDE mode only: not kept across a reboot */
    }
    s_saved_mode = m;
    return nvs_put_u8("net_mode", (uint8_t)m);
}

/* ---------- events ---------- */

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        /* An IPv6 link-local address lets mDNS answer AAAA queries too; without it
         * macOS/iOS wait 5 s for that answer before using the IPv4 one. */
        esp_netif_create_ip6_linklocal(s_sta);
    } else if (base == IP_EVENT && id == IP_EVENT_GOT_IP6) {
        ip_event_got_ip6_t *e = data;
        if (s_services && s_extra_nif && e->esp_netif == s_extra_nif) {
            mdns_netif_action(s_extra_nif, MDNS_EVENT_ENABLE_IP6 | MDNS_EVENT_ANNOUNCE_IP6);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        LOCK();
        s_st.last_reason = d->reason;
        s_st.retries++;
        if (s_st.state == PF_NET_CONNECTED && s_st.mode == PF_NET_MODE_WIFI) {
            s_st.state = PF_NET_SEARCHING;
            s_st.ip[0] = '\0';
        }
        UNLOCK();
        ESP_LOGW(TAG, "disconnected: %d (%s)", d->reason, pf_net_reason_str(d->reason));
        xEventGroupSetBits(s_ev, BIT_DISC);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        LOCK();
        strlcpy(s_st.ip, ip, sizeof(s_st.ip));
        UNLOCK();
        xEventGroupSetBits(s_ev, BIT_GOT_IP);
        /* the clock (Calculator dates, file times): once, from the internet */
        static bool sntp_on;
        if (!sntp_on) {
            esp_sntp_config_t sc = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            sc.wait_for_sync = false;
            sntp_on = esp_netif_sntp_init(&sc) == ESP_OK;
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        LOCK();
        s_st.ap_clients++;
        UNLOCK();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        LOCK();
        if (s_st.ap_clients > 0) {
            s_st.ap_clients--;
        }
        UNLOCK();
    }
}

/* ---------- scan ---------- */

static int cmp_rssi(const void *a, const void *b)
{
    return ((const pf_net_ap_t *)b)->rssi - ((const pf_net_ap_t *)a)->rssi;
}

/* caller holds s_radio */
static int scan_locked(pf_net_ap_t *out, int max)
{
    wifi_scan_config_t sc = {.show_hidden = false};
    esp_err_t err = esp_wifi_scan_start(&sc, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan: %s", esp_err_to_name(err));
        return -1;
    }
    uint16_t num = 32;
    wifi_ap_record_t *rec = calloc(num, sizeof(*rec));
    if (!rec) {
        esp_wifi_clear_ap_list();
        return -1;
    }
    esp_wifi_scan_get_ap_records(&num, rec);   /* also frees the driver's list */
    int n = 0;
    for (int i = 0; i < num; i++) {
        const char *ssid = (const char *)rec[i].ssid;
        if (!ssid[0]) {
            continue;
        }
        int j;
        for (j = 0; j < n; j++) {
            if (strcmp(out[j].ssid, ssid) == 0) {
                break;
            }
        }
        if (j < n) {                       /* same name, another AP: keep the stronger */
            if (rec[i].rssi > out[j].rssi) {
                out[j].rssi = rec[i].rssi;
            }
            continue;
        }
        if (n >= max) {
            continue;
        }
        strlcpy(out[n].ssid, ssid, sizeof(out[n].ssid));
        out[n].rssi = rec[i].rssi;
        out[n].open = rec[i].authmode == WIFI_AUTH_OPEN;
        out[n].saved = saved_index(ssid) >= 0;
        n++;
    }
    free(rec);
    qsort(out, n, sizeof(*out), cmp_rssi);
    return n;
}

int pf_net_scan(pf_net_ap_t *out, int max)
{
    if (!s_started) {
        return -1;
    }
    if (xSemaphoreTake(s_radio, pdMS_TO_TICKS(40000)) != pdTRUE) {
        return -1;
    }
    bool woke = s_radio_mode == WIFI_MODE_NULL;
    if (woke && radio_locked(WIFI_MODE_STA) != ESP_OK) {
        xSemaphoreGive(s_radio);
        return -1;
    }
    int n = scan_locked(out, max);
    xSemaphoreGive(s_radio);
    if (woke) {
        xEventGroupSetBits(s_ev, BIT_CMD);   /* net_task puts the radio back to sleep if unused */
    }
    return n;
}

/* Every access point the radio hears (hidden ones too, one entry per BSSID). */
int pf_net_scan_raw(wifi_ap_record_t *out, int max)
{
    if (!s_started) {
        return -1;
    }
    if (xSemaphoreTake(s_radio, pdMS_TO_TICKS(40000)) != pdTRUE) {
        return -1;
    }
    bool woke = s_radio_mode == WIFI_MODE_NULL;
    if (woke && radio_locked(WIFI_MODE_STA) != ESP_OK) {
        xSemaphoreGive(s_radio);
        return -1;
    }
    wifi_scan_config_t sc = {.show_hidden = true};
    int n = -1;
    if (esp_wifi_scan_start(&sc, true) == ESP_OK) {
        uint16_t num = (uint16_t)max;
        if (esp_wifi_scan_get_ap_records(&num, out) == ESP_OK) {
            n = num;
        }
        esp_wifi_clear_ap_list();
    }
    xSemaphoreGive(s_radio);
    if (woke) {
        xEventGroupSetBits(s_ev, BIT_CMD);
    }
    return n;
}

/* ---------- holding the radio (ESP-NOW) ---------- */

int pf_net_radio_hold(bool on, int channel)
{
    if (!s_started) {
        return -1;
    }
    int used = -1;
    xSemaphoreTake(s_radio, portMAX_DELAY);
    s_hold = on;
    if (on) {
        wifi_mode_t m = s_radio_mode == WIFI_MODE_NULL ? WIFI_MODE_STA : s_radio_mode;
        if (radio_locked(m) == ESP_OK || s_radio_mode != WIFI_MODE_NULL) {
            if (s_st.state != PF_NET_CONNECTED && s_st.state != PF_NET_CONNECTING && !s_st.ap_on &&
                channel >= 1 && channel <= 13) {
                esp_wifi_set_channel((uint8_t)channel, WIFI_SECOND_CHAN_NONE);
            }
            uint8_t p = 0;
            wifi_second_chan_t s2;
            if (esp_wifi_get_channel(&p, &s2) == ESP_OK) {
                used = p;
            }
            s_ps = -1;
            apply_ps();
        }
    }
    xSemaphoreGive(s_radio);
    if (!on && s_ev) {
        xEventGroupSetBits(s_ev, BIT_CMD);  /* net_task puts the radio back as the mode wants */
    }
    return used;
}

/* ---------- connect ---------- */

/* caller holds s_radio. Returns true once an IP is assigned. */
static bool try_connect(const char *ssid, const char *pass)
{
    ESP_LOGI(TAG, "joining '%s'", ssid);
    set_state(PF_NET_CONNECTING, ssid);

    /* leave whatever we were on, and swallow that disconnect event */
    if (esp_wifi_disconnect() == ESP_OK) {
        xEventGroupWaitBits(s_ev, BIT_DISC, pdTRUE, pdFALSE, pdMS_TO_TICKS(1000));
    }

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pass, sizeof(wc.sta.password));
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    wc.sta.pmf_cfg.capable = true;
    esp_wifi_set_config(WIFI_IF_STA, &wc);

    for (int attempt = 0; attempt < 2; attempt++) {
        xEventGroupClearBits(s_ev, BIT_GOT_IP | BIT_DISC);
        LOCK();
        s_st.last_reason = 0;
        UNLOCK();
        if (esp_wifi_connect() != ESP_OK) {
            break;
        }
        EventBits_t b = xEventGroupWaitBits(s_ev, BIT_GOT_IP | BIT_DISC, pdTRUE, pdFALSE,
                                            pdMS_TO_TICKS(CONNECT_TIMEOUT_MS));
        if (b & BIT_GOT_IP) {
            /* driver calls can block: never inside LOCK() (interrupts are
             * off there; blocking trips the interrupt watchdog) */
            wifi_ap_record_t info;
            int8_t rssi = esp_wifi_sta_get_ap_info(&info) == ESP_OK ? info.rssi : 0;
            LOCK();
            s_st.state = PF_NET_CONNECTED;
            strlcpy(s_st.ssid, ssid, sizeof(s_st.ssid));
            s_st.rssi = rssi;
            UNLOCK();
            ESP_LOGI(TAG, "connected to '%s', ip %s", ssid, s_st.ip);
            return true;
        }
        if (!(b & BIT_DISC)) {             /* associated but no IP in time */
            LOCK();
            s_st.last_reason = 1;
            UNLOCK();
            esp_wifi_disconnect();
            xEventGroupWaitBits(s_ev, BIT_DISC, pdTRUE, pdFALSE, pdMS_TO_TICKS(1000));
            LOCK();
            s_st.last_reason = 1;
            UNLOCK();
        }
        int r = s_st.last_reason;
        if (reason_is_password(r) || r == WIFI_REASON_NO_AP_FOUND ||
            r == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY) {
            break;                         /* retrying will not help */
        }
    }
    set_state(PF_NET_SEARCHING, NULL);
    return false;
}

static void after_connected(void)
{
    start_services();
}

static bool take_join(cred_t *out, uint32_t *id)
{
    bool have = false;
    LOCK();
    if (s_join_req != s_join_taken) {
        *out = s_join;
        *id = s_join_req;
        s_join_taken = s_join_req;
        have = true;
    }
    UNLOCK();
    return have;
}

esp_err_t pf_net_join(const char *ssid, const char *pass, uint32_t *id)
{
    if (!s_started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || (pass && strlen(pass) > 64)) {
        return ESP_ERR_INVALID_ARG;
    }
    LOCK();
    strlcpy(s_join.ssid, ssid, sizeof(s_join.ssid));
    if (pass) {
        strlcpy(s_join.pass, pass, sizeof(s_join.pass));
    } else {                                  /* NULL: use the saved password */
        int i = saved_index(ssid);
        strlcpy(s_join.pass, i >= 0 ? s_saved[i].pass : "", sizeof(s_join.pass));
    }
    uint32_t n = ++s_join_req;
    UNLOCK();
    if (id) {
        *id = n;
    }
    xEventGroupSetBits(s_ev, BIT_CMD);
    return ESP_OK;
}

/* Wait for a command (join, setting change) for up to @p ticks. */
static void wait_cmd(TickType_t ticks)
{
    xEventGroupWaitBits(s_ev, BIT_CMD, pdTRUE, pdFALSE, ticks);
}

/* Joining from any mode: wake the radio (keep the hotspot up while trying, so a
 * phone on it sees the result), and on success the mode becomes Wi-Fi. */
static void do_join(const cred_t *j, uint32_t jid)
{
    xSemaphoreTake(s_radio, portMAX_DELAY);
    if (!s_st.ap_on) {
        radio_locked(WIFI_MODE_STA);
    }
    bool ok = try_connect(j->ssid, j->pass);
    if (ok) {
        remember(j->ssid, j->pass);
    }
    xSemaphoreGive(s_radio);
    LOCK();
    s_st.join_ok = ok;
    s_st.join_done_id = jid;
    if (!ok) {
        s_st.state = PF_NET_FAILED;
        strlcpy(s_st.ssid, j->ssid, sizeof(s_st.ssid));
    }
    bool from_hotspot = s_st.ap_on;
    UNLOCK();
    if (ok) {
        after_connected();
        if (s_st.mode != PF_NET_MODE_WIFI) {
            pf_net_set_mode(PF_NET_MODE_WIFI);
            if (from_hotspot) {
                vTaskDelay(pdMS_TO_TICKS(5000));   /* let the phone read the result first */
            }
        }
    } else {
        wait_cmd(pdMS_TO_TICKS(3000));   /* let the UI show FAILED */
    }
}

static void run_off(void)
{
    hotspot(false);
    if (s_st.state == PF_NET_CONNECTED || s_st.state == PF_NET_CONNECTING) {
        xSemaphoreTake(s_radio, portMAX_DELAY);
        esp_wifi_disconnect();
        xSemaphoreGive(s_radio);
    }
    xSemaphoreTake(s_radio, portMAX_DELAY);
    radio_locked(WIFI_MODE_NULL);
    wifi_release();                    /* Off: unload the driver too */
    xSemaphoreGive(s_radio);
    set_state(PF_NET_IDLE, "");
    wait_cmd(portMAX_DELAY);
}

static void run_hotspot(int64_t *idle_since)
{
    if (!s_st.ap_on) {
        hotspot(true);
        *idle_since = esp_timer_get_time();
    }
    set_state(PF_NET_IDLE, "");
    int64_t now = esp_timer_get_time();
    if (s_st.ap_clients > 0) {
        *idle_since = now;
    }
    int left = PF_NET_HOTSPOT_IDLE_S - (int)((now - *idle_since) / 1000000);
    LOCK();
    s_st.ap_off_in = s_st.ap_clients > 0 ? -1 : (left > 0 ? left : 0);
    UNLOCK();
    if (left <= 0) {
        ESP_LOGI(TAG, "hotspot unused for %d min: off", PF_NET_HOTSPOT_IDLE_S / 60);
        pf_net_set_mode(s_saved_mode);     /* back to Wi-Fi or Off */
        return;
    }
    wait_cmd(pdMS_TO_TICKS(2000));
}

/* Wi-Fi mode, connected: sit until something happens. */
static void run_connected(void)
{
    EventBits_t b = xEventGroupWaitBits(s_ev, BIT_CMD | BIT_DISC, pdFALSE, pdFALSE, pdMS_TO_TICKS(3000));
    if (!(b & (BIT_CMD | BIT_DISC))) {
        /* refresh the signal level for the status bar (never inside LOCK) */
        wifi_ap_record_t info;
        if (esp_wifi_sta_get_ap_info(&info) == ESP_OK) {
            LOCK();
            s_st.rssi = info.rssi;
            UNLOCK();
        }
        apply_ps();
        return;
    }
    if (b & BIT_CMD) {
        xEventGroupClearBits(s_ev, BIT_CMD);   /* join or mode change: handled at the top */
        apply_ps();                            /* or the screen went on / off */
        return;
    }
    xEventGroupClearBits(s_ev, BIT_DISC);
    if (s_st.state == PF_NET_CONNECTED) {
        return;      /* stale bit, still connected */
    }
    /* dropped: quick retry on the same network first */
    cred_t c = {0};
    LOCK();
    int i = saved_index(s_st.ssid);
    if (i >= 0) {
        c = s_saved[i];
    }
    UNLOCK();
    if (c.ssid[0]) {
        vTaskDelay(pdMS_TO_TICKS(500));
        xSemaphoreTake(s_radio, portMAX_DELAY);
        bool ok = try_connect(c.ssid, c.pass);
        xSemaphoreGive(s_radio);
        if (ok) {
            after_connected();
        }
    }
}

/* Wi-Fi mode, not connected: look for a saved network; the radio sleeps in between. */
static void run_search(pf_net_ap_t *seen, int *idle_cycles)
{
    if (s_hold) {                            /* ESP-NOW: no scans, they hop channels */
        set_state(s_nsaved ? PF_NET_SEARCHING : PF_NET_IDLE, "");
        wait_cmd(pdMS_TO_TICKS(2000));
        return;
    }
    pf_runner_status_t run;
    pf_runner_get_status(&run);
    if (run.state == PF_RUN_RUNNING) {       /* an app needs the RAM: no scans until it ends */
        radio(WIFI_MODE_NULL);
        wait_cmd(pdMS_TO_TICKS(3000));
        return;
    }
    if (s_nsaved == 0) {
        radio(WIFI_MODE_NULL);         /* nothing to join: woken by a scan or join request */
        set_state(PF_NET_IDLE, "");
        wait_cmd(portMAX_DELAY);
        return;
    }
    xSemaphoreTake(s_radio, portMAX_DELAY);
    radio_locked(WIFI_MODE_STA);
    set_state(PF_NET_SEARCHING, NULL);
    int n = seen ? scan_locked(seen, 20) : -1;
    bool ok = false;
    /* strongest saved network in range first */
    for (int i = 0; i < n && !ok; i++) {
        if (!seen[i].saved) {
            continue;
        }
        cred_t c = {0};
        LOCK();
        int k = saved_index(seen[i].ssid);
        if (k >= 0) {
            c = s_saved[k];
        }
        bool other = s_join_req != s_join_taken || s_st.mode != PF_NET_MODE_WIFI;
        UNLOCK();
        if (other) {
            break;
        }
        if (k >= 0) {
            ok = try_connect(c.ssid, c.pass);
            if (ok) {
                remember(c.ssid, c.pass);   /* most recently used first */
            }
        }
    }
    if (!ok) {
        radio_locked(WIFI_MODE_NULL);       /* sleep until the next look */
    }
    xSemaphoreGive(s_radio);
    if (ok) {
        *idle_cycles = 0;
        after_connected();
        return;
    }
    set_state(PF_NET_SEARCHING, "");
    (*idle_cycles)++;
    /* look again: soon at first, then every 30 s */
    wait_cmd(pdMS_TO_TICKS(*idle_cycles < 3 ? 8000 : 30000));
}

static void net_task(void *arg)
{
    pf_net_ap_t *seen = calloc(20, sizeof(pf_net_ap_t));
    int idle_cycles = 0;
    int64_t ap_idle_since = 0;

    while (1) {
        cred_t j;
        uint32_t jid;
        if (take_join(&j, &jid)) {
            do_join(&j, jid);
            idle_cycles = 0;
            continue;
        }
        switch (s_st.mode) {
        case PF_NET_MODE_OFF:
            run_off();
            break;
        case PF_NET_MODE_HOTSPOT:
            run_hotspot(&ap_idle_since);
            break;
        default:
            if (s_st.ap_on) {
                hotspot(false);
            }
            if (s_st.state == PF_NET_CONNECTED) {
                run_connected();
            } else {
                run_search(seen, &idle_cycles);
            }
            break;
        }
    }
}

/* ---------- start ---------- */

esp_err_t pf_net_start(void)
{
    memset(&s_st, 0, sizeof(s_st));
    strlcpy(s_st.host, PF_NET_DEFAULT_HOST, sizeof(s_st.host));
    s_st.mode = PF_NET_MODE_WIFI;

    /* NVS is started (and erased if unreadable) in main (settings_nvs_start) */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) {
        s_st.nvs_ok = true;
        nvs_migrate();
        nvs_load();
    } else {
        ESP_LOGE(TAG, "NVS unavailable (%s): Wi-Fi settings will not be saved", esp_err_to_name(err));
    }
    import_sd_file();
    pf_auth_init(s_legacy_token);
    ESP_LOGI(TAG, "%d saved network(s), host %s.local, mode %s", s_nsaved, s_st.host,
             pf_net_mode_name(s_st.mode));

    s_ev = xEventGroupCreate();
    s_radio = xSemaphoreCreateMutex();
    s_svc_mu = xSemaphoreCreateMutex();
    if (!s_ev || !s_radio) {
        return ESP_ERR_NO_MEM;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, s_st.host);

    /* the driver is loaded when the radio first starts (wifi_load), not for Network = Off */
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_GOT_IP6, on_event, NULL));
    /* the radio is started by net_task for the chosen mode */
    ap_prepare();

    s_started = true;
    if (xTaskCreate(net_task, "pf_net", 4096, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
