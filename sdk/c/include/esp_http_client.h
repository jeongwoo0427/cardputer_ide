/*
 * HTTP and HTTPS requests, as ESP-IDF's esp_http_client.
 *
 *     esp_http_client_config_t cfg = {
 *         .url = "https://api.example.com/data",
 *         .crt_bundle_attach = esp_crt_bundle_attach,
 *     };
 *     esp_http_client_handle_t c = esp_http_client_init(&cfg);
 *     esp_http_client_open(c, 0);                     // 0: nothing to send
 *     int64_t len = esp_http_client_fetch_headers(c);   // -1 = not known (chunked)
 *     int status = esp_http_client_get_status_code(c);
 *     char buf[512];
 *     int n = esp_http_client_read_response(c, buf, sizeof buf - 1);
 *     buf[n > 0 ? n : 0] = '\0';
 *     esp_http_client_cleanup(c);
 *
 * Needs Wi-Fi (Network > Wi-Fi on the Cardputer). HTTPS certificates are checked
 * against ESP-IDF's certificate bundle. Two clients at a time; whatever the app
 * leaves open is closed when it ends.
 *
 * Not supported here: event_handler callbacks. esp_http_client_perform() sends the
 * request but drops the body; read it with open / fetch_headers / read as above.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/** A client made by esp_http_client_init(). */
typedef struct esp_http_client *esp_http_client_handle_t;

/** The request method. */
typedef enum {
    HTTP_METHOD_GET = 0,
    HTTP_METHOD_POST,
    HTTP_METHOD_PUT,
    HTTP_METHOD_PATCH,
    HTTP_METHOD_DELETE,
    HTTP_METHOD_HEAD,
    HTTP_METHOD_NOTIFY,
    HTTP_METHOD_SUBSCRIBE,
    HTTP_METHOD_UNSUBSCRIBE,
    HTTP_METHOD_OPTIONS,
} esp_http_client_method_t;

/** Settings for esp_http_client_init(); fields you leave out are 0. */
typedef struct {
    const char *url;                          /*!< "http://..." or "https://..." */
    esp_http_client_method_t method;          /*!< HTTP_METHOD_GET by default */
    int timeout_ms;                           /*!< 0 = 10 s */
    esp_err_t (*crt_bundle_attach)(void *conf); /*!< esp_crt_bundle_attach: HTTPS is always checked against the bundle */
    void *event_handler;                      /*!< not supported: keep NULL */
    void *user_data;                          /*!< unused */
    int buffer_size;                          /*!< unused (1024) */
    bool disable_auto_redirect;               /*!< unused */
} esp_http_client_config_t;

#define ESP_ERR_HTTP_BASE           0x7000
#define ESP_ERR_HTTP_MAX_REDIRECT   (ESP_ERR_HTTP_BASE + 1)   /*!< too many redirects */
#define ESP_ERR_HTTP_CONNECT        (ESP_ERR_HTTP_BASE + 2)   /*!< can't connect: is Wi-Fi on? */
#define ESP_ERR_HTTP_WRITE_DATA     (ESP_ERR_HTTP_BASE + 3)   /*!< sending failed */
#define ESP_ERR_HTTP_FETCH_HEADER   (ESP_ERR_HTTP_BASE + 4)   /*!< no reply headers */
#define ESP_ERR_HTTP_INVALID_TRANSPORT (ESP_ERR_HTTP_BASE + 5) /*!< not http:// or https:// */
#define ESP_ERR_HTTP_EAGAIN         (ESP_ERR_HTTP_BASE + 7)   /*!< timed out, try again */

/** Make a client; NULL if the settings are wrong or two clients are already open. */
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
/** Change the address (for the next request). */
esp_err_t esp_http_client_set_url(esp_http_client_handle_t client, const char *url);
/** Change the method (HTTP_METHOD_GET, _POST ...). */
esp_err_t esp_http_client_set_method(esp_http_client_handle_t client, esp_http_client_method_t method);
/** Change the timeout. */
esp_err_t esp_http_client_set_timeout_ms(esp_http_client_handle_t client, int timeout_ms);
/** Add or replace a request header: esp_http_client_set_header(c, "Content-Type", "application/json"). */
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key, const char *value);
/** The body esp_http_client_perform() sends (copied). */
esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data, int len);
/** Send the request and wait for the reply (follows redirects). The body is dropped:
 *  use open / fetch_headers / read to get it. */
esp_err_t esp_http_client_perform(esp_http_client_handle_t client);
/** Connect and send the request line and headers; write_len = how many body bytes you
 *  will send with esp_http_client_write() (0 for none). */
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len);
/** Send body bytes after esp_http_client_open(); returns how many, or -1. */
int esp_http_client_write(esp_http_client_handle_t client, const char *buffer, int len);
/** Wait for the reply headers; returns the body length (-1 if not known, e.g. chunked). */
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
/** Read up to len body bytes (some may come later); 0 = end, -1 = error. */
int esp_http_client_read(esp_http_client_handle_t client, char *buffer, int len);
/** Read the body until it ends or len bytes are in buffer; returns how many. */
int esp_http_client_read_response(esp_http_client_handle_t client, char *buffer, int len);
/** The reply's status code: 200 OK, 404 Not Found ... */
int esp_http_client_get_status_code(esp_http_client_handle_t client);
/** The reply's Content-Length (-1 if not sent). */
int64_t esp_http_client_get_content_length(esp_http_client_handle_t client);
/** true if the body comes in chunks (no Content-Length). */
bool esp_http_client_is_chunked_response(esp_http_client_handle_t client);
/** After a 301/302/303/307/308 reply: point the client at the new location; then close
 *  and open again. */
esp_err_t esp_http_client_set_redirection(esp_http_client_handle_t client);
/** Close the connection (the client can be opened again). */
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
/** Close and free the client. */
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);
