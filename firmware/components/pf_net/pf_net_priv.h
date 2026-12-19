#pragma once

#include "esp_err.h"

/* shared token from wifi.txt ("" = no auth) */
extern char g_pf_net_token[65];

esp_err_t pf_http_start(void);
