#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PF_NET_CONFIG_PATH "/sdcard/cpx/wifi.txt"

typedef enum {
    PF_NET_NO_CONFIG = 0,  /* wifi.txt missing or has no ssid */
    PF_NET_CONNECTING,
    PF_NET_CONNECTED,
} pf_net_state_t;

typedef struct {
    pf_net_state_t state;
    char ssid[33];
    char ip[16];
    char host[32];         /* mDNS name without ".local" */
    int  retries;
} pf_net_status_t;

/**
 * Read PF_NET_CONFIG_PATH, connect to Wi-Fi and start mDNS + the HTTP API
 * once an IP is obtained. Returns immediately; connection happens in the
 * background.
 *
 * wifi.txt (one key=value per line):
 *   ssid=MyWifi
 *   password=secret
 *   host=cardputer      (optional, mDNS name)
 *   token=xyz           (optional, required in X-CPX-Token header)
 */
esp_err_t pf_net_start(void);

void pf_net_get_status(pf_net_status_t *out);

#ifdef __cplusplus
}
#endif
