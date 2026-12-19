/*
 * Wi-Fi station + mDNS + HTTP API.
 *
 * Settings come from a text file on the SD card instead of NVS, so the
 * platform never writes into the NVS partition it shares with M5Launcher.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "pf_net.h"
#include "pf_net_priv.h"

static const char *TAG = "pf_net";

static pf_net_status_t s_status;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_pass[65];
static bool s_services_started;

char g_pf_net_token[65];

static void set_state(pf_net_state_t st, const char *ip)
{
    portENTER_CRITICAL(&s_mux);
    s_status.state = st;
    if (ip) {
        strlcpy(s_status.ip, ip, sizeof(s_status.ip));
    }
    portEXIT_CRITICAL(&s_mux);
}

void pf_net_get_status(pf_net_status_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_mux);
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static bool load_config(void)
{
    FILE *f = fopen(PF_NET_CONFIG_PATH, "r");
    if (!f) {
        ESP_LOGW(TAG, "%s not found", PF_NET_CONFIG_PATH);
        return false;
    }
    strlcpy(s_status.host, "cardputer", sizeof(s_status.host));
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        trim(line);
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq) {
            continue;
        }
        *eq = '\0';
        const char *key = line, *val = eq + 1;
        if (strcmp(key, "ssid") == 0) {
            strlcpy(s_status.ssid, val, sizeof(s_status.ssid));
        } else if (strcmp(key, "password") == 0) {
            strlcpy(s_pass, val, sizeof(s_pass));
        } else if (strcmp(key, "host") == 0 && val[0]) {
            strlcpy(s_status.host, val, sizeof(s_status.host));
        } else if (strcmp(key, "token") == 0) {
            strlcpy(g_pf_net_token, val, sizeof(g_pf_net_token));
        }
    }
    fclose(f);
    if (!s_status.ssid[0]) {
        ESP_LOGW(TAG, "%s has no ssid= line", PF_NET_CONFIG_PATH);
        return false;
    }
    ESP_LOGI(TAG, "config: ssid='%s' host='%s.local' token=%s", s_status.ssid,
             s_status.host, g_pf_net_token[0] ? "set" : "none");
    return true;
}

static void start_services(void)
{
    if (s_services_started) {
        return;
    }
    s_services_started = true;

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(s_status.host);
        mdns_instance_name_set("cpx platform");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
        ESP_LOGI(TAG, "mDNS: http://%s.local", s_status.host);
    } else {
        ESP_LOGE(TAG, "mDNS init failed");
    }
    if (pf_http_start() != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server failed to start");
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        portENTER_CRITICAL(&s_mux);
        s_status.retries++;
        portEXIT_CRITICAL(&s_mux);
        ESP_LOGW(TAG, "disconnected (reason %d), retrying", d->reason);
        set_state(PF_NET_CONNECTING, "");
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        ESP_LOGI(TAG, "connected, ip %s", ip);
        set_state(PF_NET_CONNECTED, ip);
        start_services();
    }
}

esp_err_t pf_net_start(void)
{
    memset(&s_status, 0, sizeof(s_status));
    if (!load_config()) {
        set_state(PF_NET_NO_CONFIG, NULL);
        return ESP_ERR_NOT_FOUND;
    }

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif, s_status.host);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, s_status.ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, s_pass, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    /* Modem power save adds latency to every HTTP request; dev tool, so off. */
    esp_wifi_set_ps(WIFI_PS_NONE);

    set_state(PF_NET_CONNECTING, "");
    ESP_ERROR_CHECK(esp_wifi_start());
    return ESP_OK;
}
