/*
 * HTTP and HTTPS for apps: a small table of esp_http_client handles (two at a time),
 * shared by the C imports (esp_http_client_*) and Python's requests module.
 * HTTPS is checked against ESP-IDF's certificate bundle. Whatever an app leaves open
 * is closed by pf_appapi_reset().
 */
#include <stdlib.h>
#include <string.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "pf_appapi.h"

static const char *TAG = "pf_app_http";

#define MAX_HTTP 2
static struct {
    esp_http_client_handle_t c;
    char *post;                 /* esp_http_client keeps a pointer: we keep the copy */
    bool open;
} s_http[MAX_HTTP];

static esp_http_client_handle_t get(int id)
{
    return id >= 1 && id <= MAX_HTTP ? s_http[id - 1].c : NULL;
}

static void drop(int i)
{
    if (s_http[i].c) {
        if (s_http[i].open) {
            esp_http_client_close(s_http[i].c);
        }
        esp_http_client_cleanup(s_http[i].c);
    }
    free(s_http[i].post);
    memset(&s_http[i], 0, sizeof(s_http[i]));
}

void pf_app_http_reset(void)
{
    for (int i = 0; i < MAX_HTTP; i++) {
        drop(i);
    }
}

int pf_app_http_new(const char *url, int method, int timeout_ms)
{
    int i = 0;
    while (i < MAX_HTTP && s_http[i].c) {
        i++;
    }
    if (i == MAX_HTTP) {
        ESP_LOGW(TAG, "only %d HTTP clients at a time: cleanup the old ones", MAX_HTTP);
        return -ESP_ERR_NO_MEM;
    }
    esp_http_client_config_t cfg = {
        .url = url && *url ? url : "http://localhost/",
        .method = (esp_http_client_method_t)method,
        .timeout_ms = timeout_ms > 0 ? timeout_ms : 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,      /* HTTPS: the usual CAs */
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
        .keep_alive_enable = false,
    };
    s_http[i].c = esp_http_client_init(&cfg);
    if (!s_http[i].c) {
        return -ESP_ERR_INVALID_ARG;
    }
    return i + 1;
}

esp_err_t pf_app_http_set_url(int id, const char *url)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_set_url(c, url) : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_http_set_method(int id, int method)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_set_method(c, (esp_http_client_method_t)method) : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_http_set_timeout(int id, int ms)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_set_timeout_ms(c, ms) : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_http_set_header(int id, const char *key, const char *value)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_set_header(c, key, value) : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_http_set_post(int id, const void *data, int len)
{
    esp_http_client_handle_t c = get(id);
    if (!c || len < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    int i = id - 1;
    free(s_http[i].post);
    s_http[i].post = NULL;
    if (len > 0) {
        s_http[i].post = malloc(len);
        if (!s_http[i].post) {
            return ESP_ERR_NO_MEM;
        }
        memcpy(s_http[i].post, data, len);
    }
    return esp_http_client_set_post_field(c, s_http[i].post, len);
}

static esp_err_t explain(esp_err_t err)
{
    if (err == ESP_ERR_HTTP_CONNECT) {
        ESP_LOGW(TAG, "can't connect (is Wi-Fi connected?)");
    } else if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t pf_app_http_perform(int id)
{
    esp_http_client_handle_t c = get(id);
    return c ? explain(esp_http_client_perform(c)) : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_http_open(int id, int write_len)
{
    esp_http_client_handle_t c = get(id);
    if (!c) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = esp_http_client_open(c, write_len);
    s_http[id - 1].open = err == ESP_OK;
    return explain(err);
}

int pf_app_http_write(int id, const void *buf, int len)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_write(c, buf, len) : -1;
}

int64_t pf_app_http_fetch_headers(int id)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_fetch_headers(c) : -1;
}

int pf_app_http_read(int id, void *buf, int len)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_read(c, buf, len) : -1;
}

int pf_app_http_read_response(int id, void *buf, int len)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_read_response(c, buf, len) : -1;
}

int pf_app_http_status(int id)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_get_status_code(c) : -1;
}

int64_t pf_app_http_content_length(int id)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_get_content_length(c) : -1;
}

bool pf_app_http_is_chunked(int id)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_is_chunked_response(c) : false;
}

/* a 301/302/303/307/308: point the client at the new location (esp_http_client_open
 * doesn't follow redirects by itself; perform does) */
esp_err_t pf_app_http_redirect(int id)
{
    esp_http_client_handle_t c = get(id);
    return c ? esp_http_client_set_redirection(c) : ESP_ERR_INVALID_ARG;
}

esp_err_t pf_app_http_close(int id)
{
    esp_http_client_handle_t c = get(id);
    if (!c) {
        return ESP_ERR_INVALID_ARG;
    }
    s_http[id - 1].open = false;
    return esp_http_client_close(c);
}

esp_err_t pf_app_http_cleanup(int id)
{
    if (!get(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    drop(id - 1);
    return ESP_OK;
}
