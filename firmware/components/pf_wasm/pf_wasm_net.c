/*
 * HTTP / HTTPS for C apps: ESP-IDF's esp_http_client API (sdk/c/include/esp_http_client.h)
 * on top of pf_appapi's client table. Handles are 0x70000 | id.
 *
 * Not supported: event_handler callbacks. Read the body with esp_http_client_open() ->
 * esp_http_client_fetch_headers() -> esp_http_client_read(), as in ESP-IDF's examples
 * without a handler; esp_http_client_perform() sends the request and drops the body.
 */
#include <string.h>
#include "esp_err.h"
#include "esp_log.h"
#include "wasm_export.h"
#include "pf_appapi.h"
#include "pf_crumb.h"
#include "pf_wasm_priv.h"

#define CRUMB(name) pf_crumb_set("wasm:" name)
#define H_HTTP 0x70000u
static const char *TAG = "pf_wasm_net";

/* a NUL-terminated string in app memory, bounds-checked; NULL for 0 or out of bounds */
static const char *app_str(wasm_exec_env_t env, uint32_t off)
{
    if (!off) {
        return NULL;
    }
    wasm_module_inst_t inst = wasm_runtime_get_module_inst(env);
    if (!wasm_runtime_validate_app_str_addr(inst, off)) {
        return NULL;
    }
    return wasm_runtime_addr_app_to_native(inst, off);
}

static int id_of(uint32_t h)
{
    return (h & 0xFFFF0000u) == H_HTTP ? (int)(h & 0xFFFF) : 0;
}

/* esp_http_client_config_t (sdk header): 0 url, 4 method, 8 timeout_ms, 12 crt_bundle_attach,
 * 16 event_handler, 20 user_data, 24 buffer_size, 28 disable_auto_redirect */
static uint32_t w_init(wasm_exec_env_t env, uint32_t cfg)
{
    CRUMB("esp_http_client_init");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 32);
    if (!p) {
        return 0;
    }
    uint32_t url, method, timeout, handler;
    memcpy(&url, p, 4);
    memcpy(&method, p + 4, 4);
    memcpy(&timeout, p + 8, 4);
    memcpy(&handler, p + 16, 4);
    if (handler) {
        ESP_LOGW(TAG, "event_handler isn't supported: read the body with esp_http_client_open / "
                      "esp_http_client_fetch_headers / esp_http_client_read");
    }
    int id = pf_app_http_new(app_str(env, url), (int)method, (int)timeout);
    return id > 0 ? (H_HTTP | (uint32_t)id) : 0;
}

static int32_t w_set_url(wasm_exec_env_t env, uint32_t h, const char *url)
{
    return pf_app_http_set_url(id_of(h), url);
}

static int32_t w_set_method(wasm_exec_env_t env, uint32_t h, int32_t m)
{
    return pf_app_http_set_method(id_of(h), m);
}

static int32_t w_set_timeout_ms(wasm_exec_env_t env, uint32_t h, int32_t ms)
{
    return pf_app_http_set_timeout(id_of(h), ms);
}

static int32_t w_set_header(wasm_exec_env_t env, uint32_t h, const char *k, const char *v)
{
    return pf_app_http_set_header(id_of(h), k, v);
}

static int32_t w_set_post_field(wasm_exec_env_t env, uint32_t h, uint32_t data, int32_t len)
{
    const void *p = len > 0 ? pf_wasm_app_ptr(env, data, (uint32_t)len) : NULL;
    if (len > 0 && !p) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_app_http_set_post(id_of(h), p, len > 0 ? len : 0);
}

static int32_t w_perform(wasm_exec_env_t env, uint32_t h)
{
    CRUMB("esp_http_client_perform");
    return pf_app_http_perform(id_of(h));
}

static int32_t w_open(wasm_exec_env_t env, uint32_t h, int32_t write_len)
{
    CRUMB("esp_http_client_open");
    return pf_app_http_open(id_of(h), write_len);
}

static int32_t w_write(wasm_exec_env_t env, uint32_t h, uint32_t buf, int32_t len)
{
    const void *p = len > 0 ? pf_wasm_app_ptr(env, buf, (uint32_t)len) : NULL;
    if (len > 0 && !p) {
        return -1;
    }
    return pf_app_http_write(id_of(h), p, len);
}

static int64_t w_fetch_headers(wasm_exec_env_t env, uint32_t h)
{
    CRUMB("esp_http_client_fetch_headers");
    return pf_app_http_fetch_headers(id_of(h));
}

static int32_t w_read(wasm_exec_env_t env, uint32_t h, uint32_t buf, int32_t len)
{
    CRUMB("esp_http_client_read");
    void *p = len > 0 ? pf_wasm_app_ptr(env, buf, (uint32_t)len) : NULL;
    if (len > 0 && !p) {
        return -1;
    }
    return pf_app_http_read(id_of(h), p, len);
}

static int32_t w_read_response(wasm_exec_env_t env, uint32_t h, uint32_t buf, int32_t len)
{
    CRUMB("esp_http_client_read_response");
    void *p = len > 0 ? pf_wasm_app_ptr(env, buf, (uint32_t)len) : NULL;
    if (len > 0 && !p) {
        return -1;
    }
    return pf_app_http_read_response(id_of(h), p, len);
}

static int32_t w_get_status_code(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_http_status(id_of(h));
}

static int64_t w_get_content_length(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_http_content_length(id_of(h));
}

static int32_t w_is_chunked_response(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_http_is_chunked(id_of(h));
}

static int32_t w_set_redirection(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_http_redirect(id_of(h));
}

static int32_t w_close(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_http_close(id_of(h));
}

static int32_t w_cleanup(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_http_cleanup(id_of(h));
}

/* apps set .crt_bundle_attach = esp_crt_bundle_attach as in ESP-IDF; the firmware
 * always checks HTTPS against the bundle, so this does nothing */
static int32_t w_esp_crt_bundle_attach(wasm_exec_env_t env, uint32_t conf)
{
    return ESP_OK;
}

static NativeSymbol s_net_symbols[] = {
    {"esp_http_client_init",               w_init,                 "(i)i",   NULL},
    {"esp_http_client_set_url",            w_set_url,              "(i$)i",  NULL},
    {"esp_http_client_set_method",         w_set_method,           "(ii)i",  NULL},
    {"esp_http_client_set_timeout_ms",     w_set_timeout_ms,       "(ii)i",  NULL},
    {"esp_http_client_set_header",         w_set_header,           "(i$$)i", NULL},
    {"esp_http_client_set_post_field",     w_set_post_field,       "(iii)i", NULL},
    {"esp_http_client_perform",            w_perform,              "(i)i",   NULL},
    {"esp_http_client_open",               w_open,                 "(ii)i",  NULL},
    {"esp_http_client_write",              w_write,                "(iii)i", NULL},
    {"esp_http_client_fetch_headers",      w_fetch_headers,        "(i)I",   NULL},
    {"esp_http_client_read",               w_read,                 "(iii)i", NULL},
    {"esp_http_client_read_response",      w_read_response,        "(iii)i", NULL},
    {"esp_http_client_get_status_code",    w_get_status_code,      "(i)i",   NULL},
    {"esp_http_client_get_content_length", w_get_content_length,   "(i)I",   NULL},
    {"esp_http_client_is_chunked_response", w_is_chunked_response, "(i)i",   NULL},
    {"esp_http_client_set_redirection",    w_set_redirection,      "(i)i",   NULL},
    {"esp_http_client_close",              w_close,                "(i)i",   NULL},
    {"esp_http_client_cleanup",            w_cleanup,              "(i)i",   NULL},
    {"esp_crt_bundle_attach",              w_esp_crt_bundle_attach, "(i)i",  NULL},
};

void pf_wasm_net_register(void)
{
    wasm_runtime_register_natives("env", s_net_symbols, sizeof(s_net_symbols) / sizeof(s_net_symbols[0]));
}
