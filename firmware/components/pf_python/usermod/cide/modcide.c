/*
 * Python modules for CardputerIDE apps, same scope and names as the C API:
 *   gpio.config(pin, mode, pull_up=False, pull_down=False)
 *   gpio.set_level(pin, level)   gpio.get_level(pin)
 *   gpio.MODE_DISABLE / MODE_INPUT / MODE_OUTPUT / MODE_OUTPUT_OD /
 *        MODE_INPUT_OUTPUT_OD / MODE_INPUT_OUTPUT   (ESP-IDF values)
 *   time.sleep(s)  time.sleep_ms(ms)  time.sleep_us(us)
 *   time.ticks_ms()  time.ticks_us()  time.ticks_diff(a, b)
 *   reg.read(addr)  reg.write(addr, value)   (peripheral registers only)
 */
#include "py/runtime.h"
#include "py/obj.h"
#include "py/mperrno.h"
#include "pf_py_hw.h"

static void check_pin(mp_int_t pin)
{
    if (pf_py_gpio_forbidden((int)pin)) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("GPIO%d is protected (flash/USB) or invalid"), (int)pin);
    }
}

static void check_err(int err, const char *what)
{
    if (err != 0) {
        mp_raise_msg_varg(&mp_type_OSError, MP_ERROR_TEXT("%s failed: %s"), what, pf_py_err_name(err));
    }
}

/* ---------------- gpio ---------------- */

static mp_obj_t gpio_config(size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    enum { ARG_pin, ARG_mode, ARG_pull_up, ARG_pull_down };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_pin, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_mode, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_pull_up, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false}},
        {MP_QSTR_pull_down, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos, kw, MP_ARRAY_SIZE(allowed), allowed, a);
    check_pin(a[ARG_pin].u_int);
    check_err(pf_py_gpio_config(a[ARG_pin].u_int, a[ARG_mode].u_int, a[ARG_pull_up].u_bool,
                                a[ARG_pull_down].u_bool), "gpio.config");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(gpio_config_obj, 2, gpio_config);

static mp_obj_t gpio_set_level(mp_obj_t pin, mp_obj_t level)
{
    mp_int_t p = mp_obj_get_int(pin);
    check_pin(p);
    check_err(pf_py_gpio_set_level(p, mp_obj_is_true(level) ? 1 : 0), "gpio.set_level");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(gpio_set_level_obj, gpio_set_level);

static mp_obj_t gpio_get_level(mp_obj_t pin)
{
    mp_int_t p = mp_obj_get_int(pin);
    check_pin(p);
    return MP_OBJ_NEW_SMALL_INT(pf_py_gpio_get_level(p));
}
static MP_DEFINE_CONST_FUN_OBJ_1(gpio_get_level_obj, gpio_get_level);

static const mp_rom_map_elem_t gpio_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_gpio)},
    {MP_ROM_QSTR(MP_QSTR_config), MP_ROM_PTR(&gpio_config_obj)},
    {MP_ROM_QSTR(MP_QSTR_set_level), MP_ROM_PTR(&gpio_set_level_obj)},
    {MP_ROM_QSTR(MP_QSTR_get_level), MP_ROM_PTR(&gpio_get_level_obj)},
    {MP_ROM_QSTR(MP_QSTR_MODE_DISABLE), MP_ROM_INT(0)},
    {MP_ROM_QSTR(MP_QSTR_MODE_INPUT), MP_ROM_INT(1)},
    {MP_ROM_QSTR(MP_QSTR_MODE_OUTPUT), MP_ROM_INT(2)},
    {MP_ROM_QSTR(MP_QSTR_MODE_INPUT_OUTPUT), MP_ROM_INT(3)},
    {MP_ROM_QSTR(MP_QSTR_MODE_OUTPUT_OD), MP_ROM_INT(6)},
    {MP_ROM_QSTR(MP_QSTR_MODE_INPUT_OUTPUT_OD), MP_ROM_INT(7)},
};
static MP_DEFINE_CONST_DICT(gpio_globals, gpio_globals_table);
const mp_obj_module_t cide_gpio_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&gpio_globals,
};
MP_REGISTER_MODULE(MP_QSTR_gpio, cide_gpio_module);

/* ---------------- time ---------------- */

/* Sleep in short slices so Stop (KeyboardInterrupt) ends long sleeps fast. */
static void sleep_ms(mp_int_t ms)
{
    while (ms > 0) {
        mp_int_t step = ms > 10 ? 10 : ms;
        pf_py_delay_ms((uint32_t)step);
        ms -= step;
        mp_handle_pending(true);
    }
}

static mp_obj_t time_sleep(mp_obj_t s)
{
    sleep_ms((mp_int_t)(mp_obj_get_float(s) * 1000.0f + 0.5f));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(time_sleep_obj, time_sleep);

static mp_obj_t time_sleep_ms(mp_obj_t ms)
{
    sleep_ms(mp_obj_get_int(ms));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(time_sleep_ms_obj, time_sleep_ms);

static mp_obj_t time_sleep_us(mp_obj_t us)
{
    mp_int_t u = mp_obj_get_int(us);
    if (u >= 10000) {
        sleep_ms(u / 1000);
        u %= 1000;
    }
    uint64_t end = pf_py_time_us() + (uint64_t)(u > 0 ? u : 0);
    while (pf_py_time_us() < end) {
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(time_sleep_us_obj, time_sleep_us);

/* ticks wrap like MicroPython's: 30-bit small ints, use ticks_diff */
#define TICKS_MASK 0x3fffffff
static mp_obj_t time_ticks_ms(void)
{
    return MP_OBJ_NEW_SMALL_INT((mp_int_t)((pf_py_time_us() / 1000) & TICKS_MASK));
}
static MP_DEFINE_CONST_FUN_OBJ_0(time_ticks_ms_obj, time_ticks_ms);

static mp_obj_t time_ticks_us(void)
{
    return MP_OBJ_NEW_SMALL_INT((mp_int_t)(pf_py_time_us() & TICKS_MASK));
}
static MP_DEFINE_CONST_FUN_OBJ_0(time_ticks_us_obj, time_ticks_us);

static mp_obj_t time_ticks_diff(mp_obj_t end, mp_obj_t start)
{
    mp_int_t d = (mp_obj_get_int(end) - mp_obj_get_int(start)) & TICKS_MASK;
    if (d > TICKS_MASK / 2) {
        d -= TICKS_MASK + 1;
    }
    return MP_OBJ_NEW_SMALL_INT(d);
}
static MP_DEFINE_CONST_FUN_OBJ_2(time_ticks_diff_obj, time_ticks_diff);

static const mp_rom_map_elem_t time_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_time)},
    {MP_ROM_QSTR(MP_QSTR_sleep), MP_ROM_PTR(&time_sleep_obj)},
    {MP_ROM_QSTR(MP_QSTR_sleep_ms), MP_ROM_PTR(&time_sleep_ms_obj)},
    {MP_ROM_QSTR(MP_QSTR_sleep_us), MP_ROM_PTR(&time_sleep_us_obj)},
    {MP_ROM_QSTR(MP_QSTR_ticks_ms), MP_ROM_PTR(&time_ticks_ms_obj)},
    {MP_ROM_QSTR(MP_QSTR_ticks_us), MP_ROM_PTR(&time_ticks_us_obj)},
    {MP_ROM_QSTR(MP_QSTR_ticks_diff), MP_ROM_PTR(&time_ticks_diff_obj)},
};
static MP_DEFINE_CONST_DICT(time_globals, time_globals_table);
const mp_obj_module_t cide_time_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&time_globals,
};
MP_REGISTER_MODULE(MP_QSTR_time, cide_time_module);

/* ---------------- reg ---------------- */

static uint32_t reg_addr(mp_obj_t a)
{
    uint32_t addr = (uint32_t)mp_obj_get_int_truncated(a);
    if (!pf_py_reg_allowed(addr)) {
        mp_raise_msg_varg(&mp_type_ValueError,
                          MP_ERROR_TEXT("0x%08x is not a peripheral register"), (unsigned)addr);
    }
    return addr;
}

static mp_obj_t reg_read(mp_obj_t a)
{
    return mp_obj_new_int_from_uint(pf_py_reg_read(reg_addr(a)));
}
static MP_DEFINE_CONST_FUN_OBJ_1(reg_read_obj, reg_read);

static mp_obj_t reg_write(mp_obj_t a, mp_obj_t v)
{
    pf_py_reg_write(reg_addr(a), (uint32_t)mp_obj_get_int_truncated(v));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(reg_write_obj, reg_write);

static const mp_rom_map_elem_t reg_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_reg)},
    {MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&reg_read_obj)},
    {MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&reg_write_obj)},
};
static MP_DEFINE_CONST_DICT(reg_globals, reg_globals_table);
const mp_obj_module_t cide_reg_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&reg_globals,
};
MP_REGISTER_MODULE(MP_QSTR_reg, cide_reg_module);
