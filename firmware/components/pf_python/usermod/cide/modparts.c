/*
 * Parts for Python apps (pf_appapi_parts.c underneath, shared with C apps):
 *
 *   neopixel  MicroPython's standard module for WS2812 / SK6812 LED strips:
 *             np = NeoPixel(Pin(2), 8); np[0] = (255, 0, 0); np.write()
 *   ir        IR remote: send_nec / send_raw from the built-in IR LED (G44), and
 *             Receiver(pin).read_nec() / read_raw() with a receiver module on a free pin
 *
 * Servos and the Grove sensors are pure Python libraries (servo, sht3x, bmp280) that the
 * IDE adds to the app when it imports them.
 */
#include <string.h>
#include "py/runtime.h"
#include "py/obj.h"
#include "py/mperrno.h"
#include "pf_py_hw.h"
#include "pf_py_dev.h"

int pf_py_pin_of(mp_obj_t o);

static void check(int err, const char *what)
{
    if (err != 0) {
        mp_raise_msg_varg(&mp_type_OSError, MP_ERROR_TEXT("%s failed: %s"), what, pf_py_err_name(err));
    }
}

/* ======================= neopixel ======================= */

typedef struct {
    mp_obj_base_t base;
    int id;               /* pf_app_strip id, 0 after deinit */
    int n, bpp;
} np_obj_t;

static const mp_obj_type_t neopixel_type;

static mp_obj_t np_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    enum { ARG_pin, ARG_n, ARG_bpp, ARG_timing };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_pin, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_n, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_bpp, MP_ARG_INT, {.u_int = 3}},
        {MP_QSTR_timing, MP_ARG_INT, {.u_int = 1}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all_kw_array(n_args, n_kw, args, MP_ARRAY_SIZE(allowed), allowed, a);
    if (a[ARG_bpp].u_int != 3 && a[ARG_bpp].u_int != 4) {
        mp_raise_ValueError(MP_ERROR_TEXT("bpp must be 3 or 4"));
    }
    if (a[ARG_timing].u_int != 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("only 800 kHz strips (timing=1)"));
    }
    int pin = pf_py_pin_of(a[ARG_pin].u_obj);
    int id = pf_py_strip_new(pin, a[ARG_n].u_int, a[ARG_bpp].u_int, 0);
    if (id <= 0) {
        if (id == -0x102 /* ESP_ERR_INVALID_ARG */) {
            mp_raise_msg_varg(&mp_type_ValueError,
                              MP_ERROR_TEXT("pin %d / %d LEDs not allowed (pins 1-6, 13, 15; up to 512)"),
                              pin, (int)a[ARG_n].u_int);
        }
        check(-id, "NeoPixel");
    }
    np_obj_t *self = mp_obj_malloc(np_obj_t, type);
    self->id = id;
    self->n = a[ARG_n].u_int;
    self->bpp = a[ARG_bpp].u_int;
    return MP_OBJ_FROM_PTR(self);
}

static np_obj_t *np_get(mp_obj_t o)
{
    np_obj_t *self = MP_OBJ_TO_PTR(o);
    if (!self->id) {
        mp_raise_ValueError(MP_ERROR_TEXT("NeoPixel was deinit()ed"));
    }
    return self;
}

static void np_put(np_obj_t *self, int i, mp_obj_t color)
{
    size_t len;
    mp_obj_t *c;
    mp_obj_get_array(color, &len, &c);
    if (len != (size_t)self->bpp) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("colour needs %d values"), self->bpp);
    }
    int v[4] = {0, 0, 0, 0};
    for (size_t k = 0; k < len; k++) {
        v[k] = mp_obj_get_int(c[k]);
        v[k] = v[k] < 0 ? 0 : v[k] > 255 ? 255 : v[k];
    }
    pf_py_strip_set(self->id, i, v[0], v[1], v[2], v[3]);
}

static mp_obj_t np_subscr(mp_obj_t self_in, mp_obj_t index, mp_obj_t value)
{
    np_obj_t *self = np_get(self_in);
    int i = mp_obj_get_int(index);
    if (i < 0) {
        i += self->n;
    }
    if (i < 0 || i >= self->n) {
        mp_raise_type(&mp_type_IndexError);
    }
    if (value == MP_OBJ_NULL) {
        return mp_const_none;                  /* delete: not supported */
    }
    if (value == MP_OBJ_SENTINEL) {            /* load */
        uint8_t px[4];
        pf_py_strip_get(self->id, i, px);
        mp_obj_t t[4];
        for (int k = 0; k < self->bpp; k++) {
            t[k] = MP_OBJ_NEW_SMALL_INT(px[k]);
        }
        return mp_obj_new_tuple(self->bpp, t);
    }
    np_put(self, i, value);
    return mp_const_none;
}

static mp_obj_t np_unary(mp_unary_op_t op, mp_obj_t self_in)
{
    np_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (op == MP_UNARY_OP_LEN) {
        return MP_OBJ_NEW_SMALL_INT(self->n);
    }
    return MP_OBJ_NULL;
}

static mp_obj_t np_fill(mp_obj_t self_in, mp_obj_t color)
{
    np_obj_t *self = np_get(self_in);
    for (int i = 0; i < self->n; i++) {
        np_put(self, i, color);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(np_fill_obj, np_fill);

static mp_obj_t np_write(mp_obj_t self_in)
{
    check(pf_py_strip_refresh(np_get(self_in)->id), "NeoPixel.write");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(np_write_obj, np_write);

static mp_obj_t np_deinit(mp_obj_t self_in)
{
    np_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->id) {
        pf_py_strip_del(self->id);
        self->id = 0;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(np_deinit_obj, np_deinit);

static const mp_rom_map_elem_t np_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_fill), MP_ROM_PTR(&np_fill_obj)},
    {MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&np_write_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&np_deinit_obj)},
};
static MP_DEFINE_CONST_DICT(np_locals, np_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    neopixel_type, MP_QSTR_NeoPixel, MP_TYPE_FLAG_NONE,
    make_new, np_make_new,
    subscr, np_subscr,
    unary_op, np_unary,
    locals_dict, &np_locals
    );

static const mp_rom_map_elem_t neopixel_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_neopixel)},
    {MP_ROM_QSTR(MP_QSTR_NeoPixel), MP_ROM_PTR(&neopixel_type)},
};
static MP_DEFINE_CONST_DICT(neopixel_globals, neopixel_globals_table);

const mp_obj_module_t cide_neopixel_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&neopixel_globals,
};
MP_REGISTER_MODULE(MP_QSTR_neopixel, cide_neopixel_module);

/* ======================= ir ======================= */

static mp_obj_t ir_send_nec(mp_obj_t addr, mp_obj_t cmd)
{
    int a = mp_obj_get_int(addr), c = mp_obj_get_int(cmd);
    if (a < 0 || a > 0xFFFF || c < 0 || c > 0xFF) {
        mp_raise_ValueError(MP_ERROR_TEXT("addr 0-0xFFFF, cmd 0-0xFF"));
    }
    check(pf_py_ir_send_nec(a, c), "ir.send_nec");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(ir_send_nec_obj, ir_send_nec);

static mp_obj_t ir_send_raw(size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    enum { ARG_timings, ARG_carrier };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_timings, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL}},
        {MP_QSTR_carrier, MP_ARG_INT, {.u_int = 38000}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos, kw, MP_ARRAY_SIZE(allowed), allowed, a);
    size_t len;
    mp_obj_t *items;
    mp_obj_get_array(a[ARG_timings].u_obj, &len, &items);
    if (len < 1 || len > 255) {
        mp_raise_ValueError(MP_ERROR_TEXT("1-255 timings"));
    }
    uint16_t *us = m_new(uint16_t, len);
    for (size_t i = 0; i < len; i++) {
        mp_int_t v = mp_obj_get_int(items[i]);
        us[i] = v < 0 ? 0 : v > 32767 ? 32767 : (uint16_t)v;
    }
    int err = pf_py_ir_send_raw(us, (int)len, a[ARG_carrier].u_int);
    m_del(uint16_t, us, len);
    check(err, "ir.send_raw");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(ir_send_raw_obj, 1, ir_send_raw);

typedef struct {
    mp_obj_base_t base;
    bool on;
} rx_obj_t;

static mp_obj_t rx_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    mp_arg_check_num(n_args, n_kw, 1, 1, false);
    int pin = pf_py_pin_of(args[0]);
    int err = pf_py_ir_rx_start(pin);
    if (err == 0x102 /* ESP_ERR_INVALID_ARG */) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("pin %d not allowed (1-6, 13, 15)"), pin);
    }
    if (err == 0x103 /* ESP_ERR_INVALID_STATE */) {
        mp_raise_ValueError(MP_ERROR_TEXT("one IR receiver at a time"));
    }
    check(err, "ir.Receiver");
    rx_obj_t *self = mp_obj_malloc(rx_obj_t, type);
    self->on = true;
    return MP_OBJ_FROM_PTR(self);
}

/* wait in 100 ms slices so Stop / G0 works; timeout_ms < 0 waits for good */
static int rx_wait(rx_obj_t *self, int timeout_ms, uint16_t *t, int max, uint16_t *addr, uint8_t *cmd)
{
    if (!self->on) {
        mp_raise_ValueError(MP_ERROR_TEXT("Receiver was deinit()ed"));
    }
    for (int left = timeout_ms; ; left -= 100) {
        int slice = left > 100 || left < 0 ? 100 : left;
        int r = t ? pf_py_ir_rx_raw(t, max, slice) : pf_py_ir_rx_nec(addr, cmd, slice);
        if (r < 0) {
            check(-r, "ir.Receiver");
        }
        if ((r == 1 && !t) || (r > 0 && t)) {
            return r;                          /* NEC: a frame (repeats are skipped) */
        }
        if (pf_py_stopping() || (timeout_ms >= 0 && left <= 100)) {
            return 0;
        }
    }
}

static mp_obj_t rx_read_nec(size_t n_args, const mp_obj_t *args)
{
    int timeout = n_args > 1 ? mp_obj_get_int(args[1]) : -1;
    uint16_t a = 0;
    uint8_t c = 0;
    if (!rx_wait(MP_OBJ_TO_PTR(args[0]), timeout, NULL, 0, &a, &c)) {
        return mp_const_none;
    }
    mp_obj_t t[2] = {MP_OBJ_NEW_SMALL_INT(a), MP_OBJ_NEW_SMALL_INT(c)};
    return mp_obj_new_tuple(2, t);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rx_read_nec_obj, 1, 2, rx_read_nec);

static mp_obj_t rx_read_raw(size_t n_args, const mp_obj_t *args)
{
    int timeout = n_args > 1 ? mp_obj_get_int(args[1]) : -1;
    enum { MAX = 256 };
    uint16_t *t = m_new(uint16_t, MAX);
    int n = rx_wait(MP_OBJ_TO_PTR(args[0]), timeout, t, MAX, NULL, NULL);
    mp_obj_t out = mp_const_none;
    if (n > 0) {
        out = mp_obj_new_list(0, NULL);
        for (int i = 0; i < n; i++) {
            mp_obj_list_append(out, MP_OBJ_NEW_SMALL_INT(t[i]));
        }
    }
    m_del(uint16_t, t, MAX);
    return out;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(rx_read_raw_obj, 1, 2, rx_read_raw);

static mp_obj_t rx_deinit(mp_obj_t self_in)
{
    rx_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->on) {
        pf_py_ir_rx_stop();
        self->on = false;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(rx_deinit_obj, rx_deinit);

static const mp_rom_map_elem_t rx_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_read_nec), MP_ROM_PTR(&rx_read_nec_obj)},
    {MP_ROM_QSTR(MP_QSTR_read_raw), MP_ROM_PTR(&rx_read_raw_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&rx_deinit_obj)},
};
static MP_DEFINE_CONST_DICT(rx_locals, rx_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ir_receiver_type, MP_QSTR_Receiver, MP_TYPE_FLAG_NONE,
    make_new, rx_make_new,
    locals_dict, &rx_locals
    );

static const mp_rom_map_elem_t ir_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_ir)},
    {MP_ROM_QSTR(MP_QSTR_send_nec), MP_ROM_PTR(&ir_send_nec_obj)},
    {MP_ROM_QSTR(MP_QSTR_send_raw), MP_ROM_PTR(&ir_send_raw_obj)},
    {MP_ROM_QSTR(MP_QSTR_Receiver), MP_ROM_PTR(&ir_receiver_type)},
};
static MP_DEFINE_CONST_DICT(ir_globals, ir_globals_table);

const mp_obj_module_t cide_ir_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&ir_globals,
};
MP_REGISTER_MODULE(MP_QSTR_ir, cide_ir_module);
