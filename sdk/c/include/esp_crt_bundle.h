/*
 * The certificate bundle for HTTPS: set .crt_bundle_attach = esp_crt_bundle_attach in
 * esp_http_client_config_t, as in ESP-IDF. (The firmware always checks HTTPS against
 * the bundle; the call itself does nothing.)
 */
#pragma once
#include "esp_err.h"

/** Use the root certificates of the common certificate authorities. */
esp_err_t esp_crt_bundle_attach(void *conf);
