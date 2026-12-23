#pragma once

#include <stdbool.h>
#include "esp_wifi_types.h"
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Old SD-card settings file. Read once at boot and imported into NVS. */
#define PF_NET_CONFIG_PATH "/sdcard/CardputerIDE/wifi.txt"

#define PF_NET_MAX_SAVED   5
#define PF_NET_DEFAULT_HOST "cardputer-ide"   /* mDNS: cardputer-ide.local */
#define PF_NET_AP_IP       "192.168.4.1"

/* What the radio does. One at a time; USB networking is separate and always on. */
typedef enum {
    PF_NET_MODE_OFF = 0,   /* radio off (saves battery) */
    PF_NET_MODE_WIFI,      /* join saved networks (radio sleeps while there is nothing to join) */
    PF_NET_MODE_HOTSPOT,   /* own network CardputerIDE-xxxx; turns itself off when unused */
} pf_net_mode_t;

#define PF_NET_HOTSPOT_IDLE_S 600   /* hotspot with nobody on it -> mode Off */

typedef enum {
    PF_NET_IDLE = 0,       /* no saved network */
    PF_NET_SEARCHING,      /* saved networks exist, none in range / all failed */
    PF_NET_CONNECTING,
    PF_NET_CONNECTED,
    PF_NET_FAILED,         /* last explicit join failed (see last_reason) */
} pf_net_state_t;

typedef struct {
    pf_net_state_t state;
    char ssid[33];         /* network being joined / joined */
    char ip[16];
    char host[32];         /* mDNS name without ".local" */
    int  retries;
    int  last_reason;      /* wifi_err_reason_t of the last disconnect, 0 = none */
    int8_t rssi;

    pf_net_mode_t mode;    /* setting (NVS "net_mode") */
    bool ap_on;            /* own hotspot running */
    int  ap_off_in;        /* seconds until the unused hotspot turns off, -1 = someone is on it */
    char ap_ssid[33];
    char ap_pass[17];
    int  ap_clients;

    bool nvs_ok;           /* settings are persisted (NVS "cide" namespace) */
    int  saved_count;

    uint32_t join_done_id; /* last finished pf_net_join() request */
    bool     join_ok;      /* its result; on failure see last_reason */
} pf_net_status_t;

typedef struct {
    char    ssid[33];
    int8_t  rssi;
    bool    open;          /* no password */
    bool    saved;
} pf_net_ap_t;

/**
 * Bring up networking: load settings from NVS (namespace "cide"), import the old
 * SD wifi.txt once, then run the chosen mode in a background task (Wi-Fi: join the
 * strongest saved network). HTTP API + mDNS start as soon as there is an interface.
 */
esp_err_t pf_net_start(void);

void pf_net_get_status(pf_net_status_t *out);

/** Scan for networks (blocking, ~2-4 s; wakes the radio in any mode). Sorted by signal,
 *  de-duplicated. Returns count, -1 on error. */
int pf_net_scan(pf_net_ap_t *out, int max);
/** Raw scan: every BSSID (hidden ones too), as the driver reports them. -1 on error. */
int pf_net_scan_raw(wifi_ap_record_t *out, int max);

/**
 * Join @p ssid now (saved to NVS when it works, and the mode becomes Wi-Fi; from
 * the hotspot, it stays up during the attempt). @p pass NULL = use the
 * saved password for that network. Returns immediately with a
 * request id; the request is finished when status.join_done_id >= *id, and
 * status.join_ok / last_reason tell the result.
 */
esp_err_t pf_net_join(const char *ssid, const char *pass, uint32_t *id);

/** Saved networks, most recently used first. Returns count. */
int pf_net_saved(char ssids[][33], int max);
esp_err_t pf_net_forget(const char *ssid);
bool pf_net_is_saved(const char *ssid);

/** Register more HTTP handlers when the server starts (call before pf_net_start). */
#include "esp_http_server.h"
/** WebIDE mode: start (true) or stop (false) the HTTP server and mDNS. Off by default:
 *  nothing listens until the Cardputer's WebIDE screen turns it on. */
void pf_net_set_services(bool on);
bool pf_net_services_on(void);
/** Screen off: let the Wi-Fi modem nap between beacons (ignored while WebIDE runs). */
void pf_net_set_low_power(bool on);
/** The mode kept in NVS (Wi-Fi or Off); the hotspot is never saved. */
pf_net_mode_t pf_net_saved_mode(void);
/** esp_timer time of the last request from a browser (0 = none yet). */
int64_t pf_http_last_request_us(void);
/** Our IPv4 address (network order) the last browser request came in on, 0 = none yet. */
uint32_t pf_http_last_local_ip(void);
void pf_http_set_extra(void (*reg)(httpd_handle_t));
/** Password / session check for a handler; on false it has already sent 401. */
bool pf_http_authorized(httpd_req_t *req);

/** For ESP-NOW (Messenger): keep the radio on and stop the searches (they hop channels)
 *  while held. channel 1..13 is used when not connected to a network; connected, the
 *  network's channel stays. Returns the channel in use, -1 if the radio is not available. */
int pf_net_radio_hold(bool on, int channel);

/** Serve the HTTP API and mDNS on an extra interface too (e.g. USB network). */
void pf_net_add_interface(esp_netif_t *nif);
/* Call when that interface comes up (e.g. a USB host attached) to announce the mDNS name there. */
void pf_net_interface_up(esp_netif_t *nif);

/** Choose Wi-Fi, hotspot or off (saved). Applied in the background within a moment. */
esp_err_t pf_net_set_mode(pf_net_mode_t m);
/** Change the WebIDE address name (<name>.local): 1-31 of a-z 0-9 -, not starting or ending with -.
 *  Saved in NVS and applied right away. ESP_ERR_INVALID_ARG for a bad name. */
esp_err_t pf_net_set_host(const char *name);
/** "off", "wifi", "hotspot" */
const char *pf_net_mode_name(pf_net_mode_t m);

/** Web password: required once set (NVS "cide"/webpass, salted SHA-256). */
bool pf_auth_required(void);
/** Set (pw) or remove (NULL / "") the web password; signs out all sessions. */
esp_err_t pf_auth_set_password(const char *pw);

/** Short human text for a wifi_err_reason_t. */
const char *pf_net_reason_str(int reason);

#ifdef __cplusplus
}
#endif
