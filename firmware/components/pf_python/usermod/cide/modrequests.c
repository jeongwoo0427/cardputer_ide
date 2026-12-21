/*
 * requests: HTTP and HTTPS from Python apps, as MicroPython's requests package.
 *
 *     import requests
 *     r = requests.get("https://api.example.com/data")
 *     print(r.status_code, r.json())
 *     requests.post(url, json={"t": 21.5})
 *
 * Built on pf_appapi's esp_http_client table (HTTPS checked against the certificate
 * bundle). The whole body is read into a bytes object, so it has to fit in the app's
 * memory. Needs Wi-Fi.
 */
#include <string.h>
#include "py/runtime.h"
#include "py/objstr.h"
#include "py/mperrno.h"
#include "pf_py_dev.h"
#include "pf_py_hw.h"

bool pf_py_stopping(void);

/* esp_http_client_method_t */
enum { M_GET = 0, M_POST, M_PUT, M_PATCH, M_DELETE, M_HEAD };

/* ---------- Response ---------- */

typedef struct {
    mp_obj_base_t base;
    int status;
    mp_obj_t content;       /* bytes */
} response_obj_t;

static const mp_obj_type_t response_type;

static mp_obj_t response_json(mp_obj_t self_in)
{
    response_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_obj_t json = mp_import_name(MP_QSTR_json, mp_const_none, MP_OBJ_NEW_SMALL_INT(0));
    return mp_call_function_1(mp_load_attr(json, MP_QSTR_loads), self->content);
}
static MP_DEFINE_CONST_FUN_OBJ_1(response_json_obj, response_json);

static mp_obj_t response_close(mp_obj_t self_in)
{
    return mp_const_none;   /* the connection is closed already */
}
static MP_DEFINE_CONST_FUN_OBJ_1(response_close_obj, response_close);

static void response_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest)
{
    response_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (dest[0] != MP_OBJ_NULL) {
        return;             /* read-only */
    }
    switch (attr) {
    case MP_QSTR_status_code:
        dest[0] = MP_OBJ_NEW_SMALL_INT(self->status);
        break;
    case MP_QSTR_ok:
        dest[0] = mp_obj_new_bool(self->status >= 200 && self->status < 400);
        break;
    case MP_QSTR_content:
        dest[0] = self->content;
        break;
    case MP_QSTR_text: {
        size_t len;
        const char *s = mp_obj_str_get_data(self->content, &len);
        dest[0] = mp_obj_new_str(s, len);
        break;
    }
    case MP_QSTR_json:
        dest[0] = MP_OBJ_FROM_PTR(&response_json_obj);
        dest[1] = self_in;
        break;
    case MP_QSTR_close:
        dest[0] = MP_OBJ_FROM_PTR(&response_close_obj);
        dest[1] = self_in;
        break;
    default:
        break;
    }
}

static void response_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind)
{
    response_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "<Response [%d]>", self->status);
}

static MP_DEFINE_CONST_OBJ_TYPE(
    response_type, MP_QSTR_Response, MP_TYPE_FLAG_NONE,
    print, response_print,
    attr, response_attr
    );

/* ---------- request ---------- */

static void raise_err(int err, const char *what)
{
    mp_raise_msg_varg(&mp_type_OSError, MP_ERROR_TEXT("%s: %s%s"), what, pf_py_err_name(err),
                      err == 0x7002 ? " (is Wi-Fi connected?)" : "");
}

static mp_obj_t do_request(int method, mp_obj_t url_in, mp_obj_t data, mp_obj_t json_in, mp_obj_t headers,
                           mp_obj_t timeout_in)
{
    const char *url = mp_obj_str_get_str(url_in);
    int timeout_ms = timeout_in == mp_const_none ? 10000 : (int)(mp_obj_get_float(timeout_in) * 1000);

    /* the body: json= (serialised) or data= (str / bytes) */
    const char *body = NULL;
    size_t body_len = 0;
    bool is_json = false;
    if (json_in != mp_const_none) {
        mp_obj_t json = mp_import_name(MP_QSTR_json, mp_const_none, MP_OBJ_NEW_SMALL_INT(0));
        data = mp_call_function_1(mp_load_attr(json, MP_QSTR_dumps), json_in);
        is_json = true;
    }
    if (data != mp_const_none) {
        body = mp_obj_str_get_data(data, &body_len);
    }

    int id = pf_py_http_new(url, method, timeout_ms);
    if (id <= 0) {
        raise_err(-id, "request");
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        pf_py_http_header(id, "User-Agent", "CardputerIDE");
        if (is_json) {
            pf_py_http_header(id, "Content-Type", "application/json");
        }
        if (headers != mp_const_none) {
            mp_map_t *map = mp_obj_dict_get_map(headers);
            for (size_t i = 0; i < map->alloc; i++) {
                if (mp_map_slot_is_filled(map, i)) {
                    pf_py_http_header(id, mp_obj_str_get_str(map->table[i].key), mp_obj_str_get_str(map->table[i].value));
                }
            }
        }

        int status = 0;
        for (int hop = 0; hop < 6; hop++) {
            int err = pf_py_http_open(id, (int)body_len);
            if (err) {
                raise_err(err, url);
            }
            if (body_len && pf_py_http_write(id, body, (int)body_len) < 0) {
                raise_err(0x7003, url);
            }
            pf_py_http_fetch(id);
            status = pf_py_http_status(id);
            if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && hop < 5) {
                pf_py_http_redirect(id);
                pf_py_http_close(id);
                if (status == 303) {                /* "see other": GET, no body */
                    body_len = 0;
                }
                continue;
            }
            break;
        }

        /* the body, in 1 KB pieces */
        vstr_t v;
        vstr_init(&v, 1024);
        while (!pf_py_stopping()) {
            char *dst = vstr_add_len(&v, 1024);
            int n = pf_py_http_read(id, dst, 1024);
            v.len -= 1024 - (n > 0 ? n : 0);
            if (n <= 0) {
                break;
            }
        }
        pf_py_http_cleanup(id);
        nlr_pop();

        response_obj_t *r = mp_obj_malloc(response_obj_t, &response_type);
        r->status = status;
        r->content = mp_obj_new_bytes_from_vstr(&v);
        return MP_OBJ_FROM_PTR(r);
    } else {
        pf_py_http_cleanup(id);
        nlr_jump(nlr.ret_val);
    }
}

/* request(method, url, data=None, json=None, headers=None, timeout=None) */
enum { ARG_data, ARG_json, ARG_headers, ARG_timeout };
static const mp_arg_t req_args[] = {
    {MP_QSTR_data,    MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_ROM_NONE}},
    {MP_QSTR_json,    MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_ROM_NONE}},
    {MP_QSTR_headers, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_ROM_NONE}},
    {MP_QSTR_timeout, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_ROM_NONE}},
};

static mp_obj_t call(int method, size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    mp_arg_val_t a[MP_ARRAY_SIZE(req_args)];
    /* get(url, data) like CPython: a second positional is data */
    mp_obj_t data = n_args > 1 ? pos[1] : mp_const_none;
    mp_arg_parse_all(0, NULL, kw, MP_ARRAY_SIZE(req_args), req_args, a);
    if (a[ARG_data].u_obj != mp_const_none) {
        data = a[ARG_data].u_obj;
    }
    return do_request(method, pos[0], data, a[ARG_json].u_obj, a[ARG_headers].u_obj, a[ARG_timeout].u_obj);
}

#define VERB(name, m) \
    static mp_obj_t req_##name(size_t n, const mp_obj_t *pos, mp_map_t *kw) { return call(m, n, pos, kw); } \
    static MP_DEFINE_CONST_FUN_OBJ_KW(req_##name##_obj, 1, req_##name);
VERB(get, M_GET)
VERB(post, M_POST)
VERB(put, M_PUT)
VERB(patch, M_PATCH)
VERB(delete, M_DELETE)
VERB(head, M_HEAD)

static mp_obj_t req_request(size_t n, const mp_obj_t *pos, mp_map_t *kw)
{
    static const qstr names[] = {MP_QSTR_GET, MP_QSTR_POST, MP_QSTR_PUT, MP_QSTR_PATCH, MP_QSTR_DELETE, MP_QSTR_HEAD};
    qstr m = mp_obj_str_get_qstr(pos[0]);
    for (int i = 0; i < 6; i++) {
        if (names[i] == m) {
            return call(i, n - 1, pos + 1, kw);
        }
    }
    mp_raise_ValueError(MP_ERROR_TEXT("method"));
}
static MP_DEFINE_CONST_FUN_OBJ_KW(req_request_obj, 2, req_request);

static const mp_rom_map_elem_t requests_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_requests)},
    {MP_ROM_QSTR(MP_QSTR_request), MP_ROM_PTR(&req_request_obj)},
    {MP_ROM_QSTR(MP_QSTR_get), MP_ROM_PTR(&req_get_obj)},
    {MP_ROM_QSTR(MP_QSTR_post), MP_ROM_PTR(&req_post_obj)},
    {MP_ROM_QSTR(MP_QSTR_put), MP_ROM_PTR(&req_put_obj)},
    {MP_ROM_QSTR(MP_QSTR_patch), MP_ROM_PTR(&req_patch_obj)},
    {MP_ROM_QSTR(MP_QSTR_delete), MP_ROM_PTR(&req_delete_obj)},
    {MP_ROM_QSTR(MP_QSTR_head), MP_ROM_PTR(&req_head_obj)},
    {MP_ROM_QSTR(MP_QSTR_Response), MP_ROM_PTR(&response_type)},
};
static MP_DEFINE_CONST_DICT(requests_globals, requests_globals_table);

const mp_obj_module_t cide_requests_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&requests_globals,
};
MP_REGISTER_MODULE(MP_QSTR_requests, cide_requests_module);
