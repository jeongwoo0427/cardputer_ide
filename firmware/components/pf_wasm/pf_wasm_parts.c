/*
 * Parts for C apps:
 *  - LED strips with Espressif's led_strip API (sdk/c/include/led_strip.h), handles 0x80000 | id
 *  - IR remote (sdk/c/include/ir_remote.h): ir_send_nec / ir_send_raw / ir_receiver_* / ir_receive_*
 * on top of pf_appapi (RMT). Servo and the Grove sensor drivers are header-only in the
 * SDK (LEDC and i2c_master), so they need nothing here.
 */
#include <string.h>
#include "esp_err.h"
#include "wasm_export.h"
#include "pf_appapi.h"
#include "pf_crumb.h"
#include "pf_wasm_priv.h"

#define CRUMB(name) pf_crumb_set("wasm:" name)
#define H_STRIP 0x80000u

static int strip_id(uint32_t h)
{
    return (h & 0xFFFF0000u) == H_STRIP ? (int)(h & 0xFFFF) : 0;
}

/* led_strip_config_t: 0 strip_gpio_num, 4 max_leds, 8 led_pixel_format (0 GRB, 1 GRBW),
 * 12 led_model, 16 flags. The RMT settings are chosen by the firmware. */
static int32_t w_led_strip_new_rmt_device(wasm_exec_env_t env, uint32_t cfg, uint32_t rmt_cfg, uint32_t ret)
{
    CRUMB("led_strip_new_rmt_device");
    const uint8_t *p = pf_wasm_app_ptr(env, cfg, 20);
    uint32_t *out = pf_wasm_app_ptr(env, ret, 4);
    if (!p || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    int32_t gpio;
    uint32_t n, fmt;
    memcpy(&gpio, p, 4);
    memcpy(&n, p + 4, 4);
    memcpy(&fmt, p + 8, 4);
    int id = pf_app_strip_new(gpio, (int)n, fmt == 1 ? 4 : 3, 0);
    if (id <= 0) {
        return -id;
    }
    *out = H_STRIP | (uint32_t)id;
    return ESP_OK;
}

static int32_t w_led_strip_set_pixel(wasm_exec_env_t env, uint32_t h, uint32_t i, uint32_t r, uint32_t g, uint32_t b)
{
    return pf_app_strip_set(strip_id(h), (int)i, r, g, b, 0);
}

static int32_t w_led_strip_set_pixel_rgbw(wasm_exec_env_t env, uint32_t h, uint32_t i, uint32_t r, uint32_t g,
                                          uint32_t b, uint32_t w)
{
    return pf_app_strip_set(strip_id(h), (int)i, r, g, b, w);
}

static int32_t w_led_strip_refresh(wasm_exec_env_t env, uint32_t h)
{
    CRUMB("led_strip_refresh");
    return pf_app_strip_refresh(strip_id(h));
}

static int32_t w_led_strip_clear(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_strip_clear(strip_id(h));
}

static int32_t w_led_strip_del(wasm_exec_env_t env, uint32_t h)
{
    return pf_app_strip_del(strip_id(h));
}

/* ---- IR ---- */

static int32_t w_ir_send_nec(wasm_exec_env_t env, int32_t addr, int32_t cmd)
{
    CRUMB("ir_send_nec");
    return pf_app_ir_send_nec((uint16_t)addr, (uint8_t)cmd);
}

static int32_t w_ir_send_raw(wasm_exec_env_t env, uint32_t us, int32_t count, int32_t carrier)
{
    CRUMB("ir_send_raw");
    const uint16_t *p = count > 0 ? pf_wasm_app_ptr(env, us, (uint32_t)count * 2) : NULL;
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    return pf_app_ir_send_raw(p, count, (uint32_t)carrier);
}

static int32_t w_ir_receiver_start(wasm_exec_env_t env, int32_t gpio)
{
    return pf_app_ir_rx_start(gpio);
}

static int32_t w_ir_receive_nec(wasm_exec_env_t env, uint32_t addr_off, uint32_t cmd_off, int32_t timeout_ms)
{
    CRUMB("ir_receive_nec");
    uint16_t a = 0;
    uint8_t c = 0;
    int r = 0;
    /* wait in slices so the Stop button works */
    for (int left = timeout_ms; ; left -= 100) {
        r = pf_app_ir_rx_nec(&a, &c, left > 100 || left < 0 ? 100 : left);
        if (r != 0 || pf_wasm_stopping() || (timeout_ms >= 0 && left <= 100)) {
            break;
        }
    }
    if (r == 1) {
        uint16_t *pa = addr_off ? pf_wasm_app_ptr(env, addr_off, 2) : NULL;
        uint8_t *pc = cmd_off ? pf_wasm_app_ptr(env, cmd_off, 1) : NULL;
        if (pa) {
            *pa = a;
        }
        if (pc) {
            *pc = c;
        }
    }
    return r;
}

static int32_t w_ir_receive_raw(wasm_exec_env_t env, uint32_t out_off, int32_t max, int32_t timeout_ms)
{
    CRUMB("ir_receive_raw");
    uint16_t *out = max > 0 ? pf_wasm_app_ptr(env, out_off, (uint32_t)max * 2) : NULL;
    if (!out) {
        return -ESP_ERR_INVALID_ARG;
    }
    int r = 0;
    for (int left = timeout_ms; ; left -= 100) {
        r = pf_app_ir_rx_raw(out, max, left > 100 || left < 0 ? 100 : left);
        if (r != 0 || pf_wasm_stopping() || (timeout_ms >= 0 && left <= 100)) {
            break;
        }
    }
    return r;
}

static void w_ir_receiver_stop(wasm_exec_env_t env)
{
    pf_app_ir_rx_stop();
}

static NativeSymbol s_parts_symbols[] = {
    {"led_strip_new_rmt_device", w_led_strip_new_rmt_device, "(iii)i",    NULL},
    {"led_strip_set_pixel",      w_led_strip_set_pixel,      "(iiiii)i",  NULL},
    {"led_strip_set_pixel_rgbw", w_led_strip_set_pixel_rgbw, "(iiiiii)i", NULL},
    {"led_strip_refresh",        w_led_strip_refresh,        "(i)i",      NULL},
    {"led_strip_clear",          w_led_strip_clear,          "(i)i",      NULL},
    {"led_strip_del",            w_led_strip_del,            "(i)i",      NULL},
    {"ir_send_nec",              w_ir_send_nec,              "(ii)i",     NULL},
    {"ir_send_raw",              w_ir_send_raw,              "(iii)i",    NULL},
    {"ir_receiver_start",        w_ir_receiver_start,        "(i)i",      NULL},
    {"ir_receive_nec",           w_ir_receive_nec,           "(iii)i",    NULL},
    {"ir_receive_raw",           w_ir_receive_raw,           "(iii)i",    NULL},
    {"ir_receiver_stop",         w_ir_receiver_stop,         "()",        NULL},
};

void pf_wasm_parts_register(void)
{
    wasm_runtime_register_natives("env", s_parts_symbols, sizeof(s_parts_symbols) / sizeof(s_parts_symbols[0]));
}
