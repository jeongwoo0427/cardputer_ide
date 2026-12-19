#pragma once
#include "esp_http_server.h"
/** /device endpoints (settings, password, sleep) for the web IDE. */
void device_api_register(httpd_handle_t srv);
