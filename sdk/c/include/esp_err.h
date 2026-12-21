/* CardputerIDE SDK — same names and values as ESP-IDF esp_err.h */
#pragma once
#include <stdint.h>

/** Result of an ESP-IDF call: ESP_OK, or an ESP_ERR_ code. */
typedef int esp_err_t;

#define ESP_OK                    0     /*!< it worked */
#define ESP_FAIL                 -1     /*!< it failed (no more detail) */
#define ESP_ERR_NO_MEM          0x101   /*!< out of memory */
#define ESP_ERR_INVALID_ARG     0x102   /*!< a wrong argument (a pin or channel the app may not use, ...) */
#define ESP_ERR_INVALID_STATE   0x103   /*!< not now: not set up yet, or already in use */
#define ESP_ERR_INVALID_SIZE    0x104   /*!< a wrong size */
#define ESP_ERR_NOT_FOUND       0x105   /*!< nothing there (no device answered, ...) */
#define ESP_ERR_NOT_SUPPORTED   0x106   /*!< the Cardputer can't do that */
#define ESP_ERR_TIMEOUT         0x107   /*!< it took too long (no key within the timeout, ...) */
#define ESP_ERR_INVALID_RESPONSE 0x108  /*!< a device answered with something unexpected */
#define ESP_ERR_INVALID_CRC     0x109   /*!< a reply failed its checksum */

/* Platform prints the error like ESP-IDF and stops the app. */
void cide_abort_on_error(esp_err_t err, const char *file, int line, const char *expr);

/** Call x; if it does not return ESP_OK, print the error, the file and the line, and
 *  stop the app (as ESP-IDF does). */
#define ESP_ERROR_CHECK(x) do {                                         \
        esp_err_t err_rc_ = (x);                                        \
        if (err_rc_ != ESP_OK) {                                        \
            cide_abort_on_error(err_rc_, __FILE__, __LINE__, #x);        \
        }                                                               \
    } while (0)

/** The name of an error code, for logs ("ESP_ERR_TIMEOUT"). */
static inline const char *esp_err_to_name(esp_err_t code)
{
    switch (code) {
    case ESP_OK: return "ESP_OK";
    case ESP_FAIL: return "ESP_FAIL";
    case ESP_ERR_NO_MEM: return "ESP_ERR_NO_MEM";
    case ESP_ERR_INVALID_ARG: return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE: return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_INVALID_SIZE: return "ESP_ERR_INVALID_SIZE";
    case ESP_ERR_NOT_FOUND: return "ESP_ERR_NOT_FOUND";
    case ESP_ERR_NOT_SUPPORTED: return "ESP_ERR_NOT_SUPPORTED";
    case ESP_ERR_TIMEOUT: return "ESP_ERR_TIMEOUT";
    default: return "ERROR";
    }
}
