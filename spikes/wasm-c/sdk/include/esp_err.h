#pragma once
#include <stdio.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_TIMEOUT 0x107
const char *esp_err_to_name(esp_err_t code);
void cide_abort_on_error(esp_err_t err, const char *file, int line, const char *expr);
#define ESP_ERROR_CHECK(x) do { esp_err_t err_rc_ = (x); \
    if (err_rc_ != ESP_OK) cide_abort_on_error(err_rc_, __FILE__, __LINE__, #x); } while (0)
