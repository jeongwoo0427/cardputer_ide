/* CardputerIDE SDK — same names and values as ESP-IDF esp_err.h */
#pragma once
#include <stdint.h>

typedef int esp_err_t;

#define ESP_OK                    0
#define ESP_FAIL                 -1
#define ESP_ERR_NO_MEM          0x101
#define ESP_ERR_INVALID_ARG     0x102
#define ESP_ERR_INVALID_STATE   0x103
#define ESP_ERR_INVALID_SIZE    0x104
#define ESP_ERR_NOT_FOUND       0x105
#define ESP_ERR_NOT_SUPPORTED   0x106
#define ESP_ERR_TIMEOUT         0x107

/* Platform prints the error like ESP-IDF and stops the app. */
void cide_abort_on_error(esp_err_t err, const char *file, int line, const char *expr);

#define ESP_ERROR_CHECK(x) do {                                         \
        esp_err_t err_rc_ = (x);                                        \
        if (err_rc_ != ESP_OK) {                                        \
            cide_abort_on_error(err_rc_, __FILE__, __LINE__, #x);        \
        }                                                               \
    } while (0)
