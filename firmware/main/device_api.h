#pragma once
#include "esp_http_server.h"
/** /device endpoints (settings, password, sleep) for the web IDE. */
void device_api_register(httpd_handle_t srv);
/** /screen: the screen mirror and keys for the WebIDE (screen_api.c). */
void screen_api_register(httpd_handle_t srv);
/** /repl: the Python REPL for the WebIDE (repl_api.c). */
void repl_api_register(httpd_handle_t srv);
