#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "esp_http_server.h"

/* API token ("" = no auth). From NVS "cpx"/token (or the imported wifi.txt). */
extern char g_pf_net_token[65];

esp_err_t pf_http_start(void);

/* Captive-portal DNS: answers every A query with the hotspot address.
 * Started with the hotspot; idempotent. */
void pf_dns_start(void);

/* API token check: X-CPX-Token header or ?token= query. Sends 401 itself. */
bool pf_http_authorized(httpd_req_t *req);

/* Setup page, /wifi endpoints and the captive-portal redirect. */
void pf_web_register(httpd_handle_t srv);
esp_err_t pf_web_not_found(httpd_req_t *req);

/* Web IDE files (pf_files.c). */
void pf_files_register(httpd_handle_t srv);
bool pf_files_have_ide(void);
esp_err_t pf_files_send_static(httpd_req_t *req, const char *rel);
