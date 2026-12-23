/*
 * Device modules for Python apps, on the device API shared with C apps (pf_appapi):
 *
 *   machine   MicroPython's standard hardware module (subset):
 *             Pin, PWM, ADC, I2C, I2S - the same calls as on any ESP32 board
 *   lcd       the 240 x 135 display, with the calls of the common st7789 drivers:
 *             fill, pixel, fill_rect, rect, hline, vline, line, text, blit_buffer,
 *             brightness, color565 and colour constants
 *   cardputer this board: keyboard (read_key, keyboard_init), motion sensor
 *             (imu_init), speaker volume / mic gain, and the board's pins
 *
 * MicroPython's own framebuf module (extmod) is built in too: draw into a
 * framebuf.FrameBuffer(..., framebuf.RGB565) and show it with lcd.blit_buffer().
 */
#include <string.h>
#include "py/runtime.h"
#include "py/obj.h"
#include "py/mperrno.h"
#include "py/objstr.h"
#include "pf_py_hw.h"
#include "pf_py_dev.h"

static void dev_check(int err, const char *what)
{
    if (err != 0) {
        mp_raise_msg_varg(&mp_type_OSError, MP_ERROR_TEXT("%s failed: %s"), what, pf_py_err_name(err));
    }
}

static int pin_of(mp_obj_t o);

/* ======================= machine.Pin ======================= */

#define PIN_IN         1      /* GPIO_MODE_INPUT */
#define PIN_OUT        3      /* GPIO_MODE_INPUT_OUTPUT: an output that value() can read back */
#define PIN_OPEN_DRAIN 7      /* GPIO_MODE_INPUT_OUTPUT_OD */
#define PULL_UP        1
#define PULL_DOWN      2

typedef struct {
    mp_obj_base_t base;
    int pin;
} pin_obj_t;

static const mp_obj_type_t machine_pin_type;

static void pin_init_helper(pin_obj_t *self, size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    enum { ARG_mode, ARG_pull, ARG_value };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_mode, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_pull, MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_value, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos, kw, MP_ARRAY_SIZE(allowed), allowed, a);
    int mode = a[ARG_mode].u_obj == mp_const_none ? PIN_IN : mp_obj_get_int(a[ARG_mode].u_obj);
    int pull = a[ARG_pull].u_obj == mp_const_none ? 0 : mp_obj_get_int(a[ARG_pull].u_obj);
    if (a[ARG_value].u_obj != mp_const_none) {
        pf_py_gpio_set_level(self->pin, mp_obj_is_true(a[ARG_value].u_obj));
    }
    dev_check(pf_py_gpio_config(self->pin, mode, pull == PULL_UP, pull == PULL_DOWN), "Pin");
    if (a[ARG_value].u_obj != mp_const_none) {
        pf_py_gpio_set_level(self->pin, mp_obj_is_true(a[ARG_value].u_obj));
    }
}

static mp_obj_t pin_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    mp_arg_check_num(n_args, n_kw, 1, MP_OBJ_FUN_ARGS_MAX, true);
    int pin = mp_obj_get_int(args[0]);
    if (pf_py_gpio_forbidden(pin)) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("GPIO%d is protected (flash/USB) or invalid"), pin);
    }
    pin_obj_t *self = mp_obj_malloc(pin_obj_t, type);
    self->pin = pin;
    if (n_args > 1 || n_kw > 0) {
        mp_map_t kw;
        mp_map_init_fixed_table(&kw, n_kw, args + n_args);
        pin_init_helper(self, n_args - 1, args + 1, &kw);
    }
    return MP_OBJ_FROM_PTR(self);
}

static void pin_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind)
{
    pin_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "Pin(%d)", self->pin);
}

static mp_obj_t pin_init(size_t n_args, const mp_obj_t *args, mp_map_t *kw)
{
    pin_init_helper(MP_OBJ_TO_PTR(args[0]), n_args - 1, args + 1, kw);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(pin_init_obj, 1, pin_init);

static mp_obj_t pin_value(size_t n_args, const mp_obj_t *args)
{
    pin_obj_t *self = MP_OBJ_TO_PTR(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(pf_py_gpio_get_level(self->pin));
    }
    pf_py_gpio_set_level(self->pin, mp_obj_is_true(args[1]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pin_value_obj, 1, 2, pin_value);

static mp_obj_t pin_call(mp_obj_t self_in, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    mp_arg_check_num(n_args, n_kw, 0, 1, false);
    mp_obj_t a[2] = {self_in, n_args ? args[0] : MP_OBJ_NULL};
    return pin_value(n_args + 1, a);
}

static mp_obj_t pin_on(mp_obj_t self_in)
{
    pf_py_gpio_set_level(((pin_obj_t *)MP_OBJ_TO_PTR(self_in))->pin, 1);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(pin_on_obj, pin_on);

static mp_obj_t pin_off(mp_obj_t self_in)
{
    pf_py_gpio_set_level(((pin_obj_t *)MP_OBJ_TO_PTR(self_in))->pin, 0);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(pin_off_obj, pin_off);

static const mp_rom_map_elem_t pin_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_init), MP_ROM_PTR(&pin_init_obj)},
    {MP_ROM_QSTR(MP_QSTR_value), MP_ROM_PTR(&pin_value_obj)},
    {MP_ROM_QSTR(MP_QSTR_on), MP_ROM_PTR(&pin_on_obj)},
    {MP_ROM_QSTR(MP_QSTR_off), MP_ROM_PTR(&pin_off_obj)},
    {MP_ROM_QSTR(MP_QSTR_IN), MP_ROM_INT(PIN_IN)},
    {MP_ROM_QSTR(MP_QSTR_OUT), MP_ROM_INT(PIN_OUT)},
    {MP_ROM_QSTR(MP_QSTR_OPEN_DRAIN), MP_ROM_INT(PIN_OPEN_DRAIN)},
    {MP_ROM_QSTR(MP_QSTR_PULL_UP), MP_ROM_INT(PULL_UP)},
    {MP_ROM_QSTR(MP_QSTR_PULL_DOWN), MP_ROM_INT(PULL_DOWN)},
};
static MP_DEFINE_CONST_DICT(pin_locals, pin_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(machine_pin_type, MP_QSTR_Pin, MP_TYPE_FLAG_NONE,
                                make_new, pin_make_new, print, pin_print, call, pin_call,
                                locals_dict, &pin_locals);

/* a pin number from an int or a Pin */
static int pin_of(mp_obj_t o)
{
    if (mp_obj_is_type(o, &machine_pin_type)) {
        return ((pin_obj_t *)MP_OBJ_TO_PTR(o))->pin;
    }
    return mp_obj_get_int(o);
}

/* for the other modules (neopixel, ir) */
int pf_py_pin_of(mp_obj_t o)
{
    return pin_of(o);
}

/* ======================= machine.PWM ======================= */

/* LEDC channels 0, 2-7 and timers 0, 2, 3 (1 is the backlight's); PWMs with the same
 * frequency share a timer, as in MicroPython's esp32 port */
static uint8_t s_pwm_ch;               /* bit per channel in use */
static uint32_t s_tm_freq[4];
static uint8_t s_tm_bits[4];
static uint8_t s_tm_users[4];

typedef struct {
    mp_obj_base_t base;
    int pin, ch, timer;
    uint32_t duty16;
    bool active;
} pwm_obj_t;

static int bits_for(uint32_t hz)
{
    int b = 14;
    while (b > 1 && (uint64_t)hz << b > 80000000ULL) {
        b--;
    }
    return b;
}

static void pwm_release_timer(int t)
{
    if (t >= 0 && s_tm_users[t] && --s_tm_users[t] == 0) {
        s_tm_freq[t] = 0;
    }
}

static int pwm_take_timer(uint32_t hz)
{
    static const int timers[] = {0, 2, 3};
    for (int i = 0; i < 3; i++) {
        int t = timers[i];
        if (s_tm_users[t] && s_tm_freq[t] == hz) {
            s_tm_users[t]++;
            return t;
        }
    }
    for (int i = 0; i < 3; i++) {
        int t = timers[i];
        if (!s_tm_users[t]) {
            int bits = bits_for(hz);
            dev_check(pf_py_ledc_timer(t, bits, hz), "PWM frequency");
            s_tm_freq[t] = hz;
            s_tm_bits[t] = (uint8_t)bits;
            s_tm_users[t] = 1;
            return t;
        }
    }
    mp_raise_ValueError(MP_ERROR_TEXT("out of PWM timers: at most 3 different frequencies at once"));
}

static uint32_t duty_for(pwm_obj_t *self)
{
    int bits = s_tm_bits[self->timer];
    return self->duty16 >= 65535 ? (1u << bits) : (self->duty16 >> (16 - bits));
}

static void pwm_apply(pwm_obj_t *self)
{
    dev_check(pf_py_ledc_duty(self->ch, duty_for(self)), "PWM duty");
}

static mp_obj_t pwm_set_freq(pwm_obj_t *self, uint32_t hz)
{
    if (hz < 1 || hz > 40000000) {
        mp_raise_ValueError(MP_ERROR_TEXT("freq must be 1 Hz - 40 MHz"));
    }
    int old = self->timer;
    pwm_release_timer(old);
    self->timer = pwm_take_timer(hz);
    dev_check(pf_py_ledc_channel(self->ch, self->pin, self->timer, duty_for(self)), "PWM");
    return mp_const_none;
}

static mp_obj_t pwm_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    enum { ARG_pin, ARG_freq, ARG_duty_u16, ARG_duty };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_pin, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_freq, MP_ARG_INT, {.u_int = 5000}},
        {MP_QSTR_duty_u16, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1}},
        {MP_QSTR_duty, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    mp_arg_parse_all(n_args, args, &kw, MP_ARRAY_SIZE(allowed), allowed, a);
    int ch = -1;
    for (int c = 0; c < 8; c++) {
        if (c != 1 && !(s_pwm_ch & (1 << c))) {
            ch = c;
            break;
        }
    }
    if (ch < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("out of PWM channels (7)"));
    }
    pwm_obj_t *self = mp_obj_malloc(pwm_obj_t, type);
    self->pin = pin_of(a[ARG_pin].u_obj);
    self->ch = ch;
    self->timer = -1;
    self->duty16 = a[ARG_duty_u16].u_int >= 0 ? (uint32_t)a[ARG_duty_u16].u_int
                 : a[ARG_duty].u_int >= 0 ? (uint32_t)(a[ARG_duty].u_int * 65535 / 1023) : 32768;
    s_pwm_ch |= 1 << ch;
    self->active = true;
    pwm_set_freq(self, (uint32_t)a[ARG_freq].u_int);
    return MP_OBJ_FROM_PTR(self);
}

static void pwm_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind)
{
    pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "PWM(Pin(%d), freq=%u, duty_u16=%u)", self->pin, (unsigned)s_tm_freq[self->timer < 0 ? 0 : self->timer],
              (unsigned)self->duty16);
}

static pwm_obj_t *pwm_live(mp_obj_t o)
{
    pwm_obj_t *self = MP_OBJ_TO_PTR(o);
    if (!self->active) {
        mp_raise_ValueError(MP_ERROR_TEXT("PWM is deinitialised"));
    }
    return self;
}

static mp_obj_t pwm_freq(size_t n_args, const mp_obj_t *args)
{
    pwm_obj_t *self = pwm_live(args[0]);
    if (n_args == 1) {
        return mp_obj_new_int_from_uint(s_tm_freq[self->timer]);
    }
    return pwm_set_freq(self, (uint32_t)mp_obj_get_int(args[1]));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pwm_freq_obj, 1, 2, pwm_freq);

static mp_obj_t pwm_duty_u16(size_t n_args, const mp_obj_t *args)
{
    pwm_obj_t *self = pwm_live(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(self->duty16);
    }
    mp_int_t d = mp_obj_get_int(args[1]);
    self->duty16 = d < 0 ? 0 : d > 65535 ? 65535 : (uint32_t)d;
    pwm_apply(self);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pwm_duty_u16_obj, 1, 2, pwm_duty_u16);

static mp_obj_t pwm_duty(size_t n_args, const mp_obj_t *args)
{
    pwm_obj_t *self = pwm_live(args[0]);
    if (n_args == 1) {
        return MP_OBJ_NEW_SMALL_INT(self->duty16 * 1023 / 65535);
    }
    mp_int_t d = mp_obj_get_int(args[1]);
    self->duty16 = d <= 0 ? 0 : d >= 1023 ? 65535 : (uint32_t)(d * 65535 / 1023);
    pwm_apply(self);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(pwm_duty_obj, 1, 2, pwm_duty);

static mp_obj_t pwm_deinit(mp_obj_t self_in)
{
    pwm_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->active) {
        pf_py_ledc_stop(self->ch);
        pwm_release_timer(self->timer);
        s_pwm_ch &= ~(1 << self->ch);
        self->active = false;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(pwm_deinit_obj, pwm_deinit);

static const mp_rom_map_elem_t pwm_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_freq), MP_ROM_PTR(&pwm_freq_obj)},
    {MP_ROM_QSTR(MP_QSTR_duty_u16), MP_ROM_PTR(&pwm_duty_u16_obj)},
    {MP_ROM_QSTR(MP_QSTR_duty), MP_ROM_PTR(&pwm_duty_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&pwm_deinit_obj)},
};
static MP_DEFINE_CONST_DICT(pwm_locals, pwm_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(machine_pwm_type, MP_QSTR_PWM, MP_TYPE_FLAG_NONE,
                                make_new, pwm_make_new, print, pwm_print, locals_dict, &pwm_locals);

/* ======================= machine.ADC ======================= */

typedef struct {
    mp_obj_base_t base;
    int ch, atten;
} adc_obj_t;

static mp_obj_t adc_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    enum { ARG_pin, ARG_atten };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_pin, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_atten, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 3}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    mp_arg_parse_all(n_args, args, &kw, MP_ARRAY_SIZE(allowed), allowed, a);
    int pin = pin_of(a[ARG_pin].u_obj);
    if (pin < 1 || pin > 10) {
        mp_raise_ValueError(MP_ERROR_TEXT("ADC pins are GPIO1-10 (ADC1)"));
    }
    adc_obj_t *self = mp_obj_malloc(adc_obj_t, type);
    self->ch = pin - 1;
    self->atten = (int)a[ARG_atten].u_int & 3;
    return MP_OBJ_FROM_PTR(self);
}

static int adc_raw(adc_obj_t *self)
{
    int raw = 0;
    dev_check(pf_py_adc_read(self->ch, self->atten, &raw), "ADC read");
    return raw;
}

static mp_obj_t adc_read_u16(mp_obj_t self_in)
{
    return MP_OBJ_NEW_SMALL_INT(adc_raw(MP_OBJ_TO_PTR(self_in)) * 65535 / 4095);
}
static MP_DEFINE_CONST_FUN_OBJ_1(adc_read_u16_obj, adc_read_u16);

static mp_obj_t adc_read(mp_obj_t self_in)
{
    return MP_OBJ_NEW_SMALL_INT(adc_raw(MP_OBJ_TO_PTR(self_in)));
}
static MP_DEFINE_CONST_FUN_OBJ_1(adc_read_obj, adc_read);

static mp_obj_t adc_read_uv(mp_obj_t self_in)
{
    adc_obj_t *self = MP_OBJ_TO_PTR(self_in);
    int raw = adc_raw(self), mv = 0;
    dev_check(pf_py_adc_mv(self->ch, self->atten, raw, &mv), "ADC calibration");
    return mp_obj_new_int(mv * 1000);
}
static MP_DEFINE_CONST_FUN_OBJ_1(adc_read_uv_obj, adc_read_uv);

static mp_obj_t adc_atten(mp_obj_t self_in, mp_obj_t a)
{
    ((adc_obj_t *)MP_OBJ_TO_PTR(self_in))->atten = mp_obj_get_int(a) & 3;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(adc_atten_obj, adc_atten);

static const mp_rom_map_elem_t adc_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_read_u16), MP_ROM_PTR(&adc_read_u16_obj)},
    {MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&adc_read_obj)},
    {MP_ROM_QSTR(MP_QSTR_read_uv), MP_ROM_PTR(&adc_read_uv_obj)},
    {MP_ROM_QSTR(MP_QSTR_atten), MP_ROM_PTR(&adc_atten_obj)},
    {MP_ROM_QSTR(MP_QSTR_ATTN_0DB), MP_ROM_INT(0)},
    {MP_ROM_QSTR(MP_QSTR_ATTN_2_5DB), MP_ROM_INT(1)},
    {MP_ROM_QSTR(MP_QSTR_ATTN_6DB), MP_ROM_INT(2)},
    {MP_ROM_QSTR(MP_QSTR_ATTN_11DB), MP_ROM_INT(3)},
};
static MP_DEFINE_CONST_DICT(adc_locals, adc_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(machine_adc_type, MP_QSTR_ADC, MP_TYPE_FLAG_NONE,
                                make_new, adc_make_new, locals_dict, &adc_locals);

/* ======================= machine.I2C ======================= */

typedef struct {
    mp_obj_base_t base;
    int id, bus;
    uint32_t freq;
    uint8_t addr[8];
    uint8_t dev[8];
} i2c_obj_t;

static mp_obj_t i2c_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    enum { ARG_id, ARG_scl, ARG_sda, ARG_freq };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_id, MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_scl, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_sda, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_freq, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 400000}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    mp_arg_parse_all(n_args, args, &kw, MP_ARRAY_SIZE(allowed), allowed, a);
    int id = (int)a[ARG_id].u_int;
    if (id != 0 && id != 1) {
        mp_raise_ValueError(MP_ERROR_TEXT("I2C(0): internal bus (SDA 8, SCL 9); I2C(1): Grove (SDA 2, SCL 1)"));
    }
    int sda = id ? 2 : 8, scl = id ? 1 : 9;
    if ((a[ARG_sda].u_obj != mp_const_none && pin_of(a[ARG_sda].u_obj) != sda) ||
        (a[ARG_scl].u_obj != mp_const_none && pin_of(a[ARG_scl].u_obj) != scl)) {
        mp_raise_ValueError(MP_ERROR_TEXT("I2C(0) is SDA 8 / SCL 9, I2C(1) is SDA 2 / SCL 1"));
    }
    i2c_obj_t *self = mp_obj_malloc(i2c_obj_t, type);
    self->id = id;
    self->freq = (uint32_t)a[ARG_freq].u_int;
    memset(self->addr, 0xFF, sizeof(self->addr));
    memset(self->dev, 0, sizeof(self->dev));
    self->bus = pf_py_i2c_bus(sda, scl, self->freq);
    if (!self->bus) {
        mp_raise_OSError(MP_ENODEV);
    }
    return MP_OBJ_FROM_PTR(self);
}

static void i2c_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind)
{
    i2c_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "I2C(%d, scl=%d, sda=%d, freq=%u)", self->id, self->id ? 1 : 9, self->id ? 2 : 8, (unsigned)self->freq);
}

/* one device per address, made on first use */
static int i2c_dev(i2c_obj_t *self, mp_int_t addr)
{
    if (addr < 0 || addr > 0x7F) {
        mp_raise_ValueError(MP_ERROR_TEXT("I2C address is 0-0x7F"));
    }
    for (int i = 0; i < 8; i++) {
        if (self->dev[i] && self->addr[i] == addr) {
            return self->dev[i];
        }
    }
    for (int i = 0; i < 8; i++) {
        if (!self->dev[i]) {
            int d = pf_py_i2c_add(self->bus, (int)addr, self->freq);
            if (!d) {
                mp_raise_OSError(MP_ENODEV);
            }
            self->dev[i] = (uint8_t)d;
            self->addr[i] = (uint8_t)addr;
            return d;
        }
    }
    mp_raise_ValueError(MP_ERROR_TEXT("at most 8 I2C devices"));
}

static void i2c_check(int err)
{
    if (err != 0) {
        mp_raise_OSError(err == 0x107 /* ESP_ERR_TIMEOUT */ ? MP_ETIMEDOUT : MP_ENODEV);
    }
}

static mp_obj_t i2c_scan(mp_obj_t self_in)
{
    i2c_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_obj_t list = mp_obj_new_list(0, NULL);
    for (int a = 0x08; a < 0x78; a++) {
        if (pf_py_i2c_probe(self->bus, a) == 0) {
            mp_obj_list_append(list, MP_OBJ_NEW_SMALL_INT(a));
        }
    }
    return list;
}
static MP_DEFINE_CONST_FUN_OBJ_1(i2c_scan_obj, i2c_scan);

static mp_obj_t i2c_readfrom(size_t n_args, const mp_obj_t *args)
{
    i2c_obj_t *self = MP_OBJ_TO_PTR(args[0]);
    int d = i2c_dev(self, mp_obj_get_int(args[1]));
    vstr_t v;
    vstr_init_len(&v, mp_obj_get_int(args[2]));
    i2c_check(pf_py_i2c_xfer(d, NULL, 0, (uint8_t *)v.buf, v.len));
    return mp_obj_new_bytes_from_vstr(&v);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(i2c_readfrom_obj, 3, 4, i2c_readfrom);

static mp_obj_t i2c_readfrom_into(size_t n_args, const mp_obj_t *args)
{
    i2c_obj_t *self = MP_OBJ_TO_PTR(args[0]);
    int d = i2c_dev(self, mp_obj_get_int(args[1]));
    mp_buffer_info_t b;
    mp_get_buffer_raise(args[2], &b, MP_BUFFER_WRITE);
    i2c_check(pf_py_i2c_xfer(d, NULL, 0, b.buf, b.len));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(i2c_readfrom_into_obj, 3, 4, i2c_readfrom_into);

static mp_obj_t i2c_writeto(size_t n_args, const mp_obj_t *args)
{
    i2c_obj_t *self = MP_OBJ_TO_PTR(args[0]);
    int d = i2c_dev(self, mp_obj_get_int(args[1]));
    mp_buffer_info_t b;
    mp_get_buffer_raise(args[2], &b, MP_BUFFER_READ);
    i2c_check(pf_py_i2c_xfer(d, b.buf, b.len, NULL, 0));
    return MP_OBJ_NEW_SMALL_INT(b.len);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(i2c_writeto_obj, 3, 4, i2c_writeto);

/* register address bytes (addrsize 8 or 16, big endian) */
static size_t mem_addr(uint8_t *out, mp_int_t memaddr, mp_int_t addrsize)
{
    if (addrsize == 16) {
        out[0] = (uint8_t)(memaddr >> 8);
        out[1] = (uint8_t)memaddr;
        return 2;
    }
    out[0] = (uint8_t)memaddr;
    return 1;
}

static const mp_arg_t mem_args[] = {
    {MP_QSTR_addr, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
    {MP_QSTR_memaddr, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
    {MP_QSTR_arg, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
    {MP_QSTR_addrsize, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 8}},
};

static mp_obj_t i2c_readfrom_mem(size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    mp_arg_val_t a[4];
    mp_arg_parse_all(n_args - 1, pos + 1, kw, 4, mem_args, a);
    i2c_obj_t *self = MP_OBJ_TO_PTR(pos[0]);
    int d = i2c_dev(self, a[0].u_int);
    uint8_t reg[2];
    size_t rl = mem_addr(reg, a[1].u_int, a[3].u_int);
    vstr_t v;
    vstr_init_len(&v, mp_obj_get_int(a[2].u_obj));
    i2c_check(pf_py_i2c_xfer(d, reg, rl, (uint8_t *)v.buf, v.len));
    return mp_obj_new_bytes_from_vstr(&v);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(i2c_readfrom_mem_obj, 1, i2c_readfrom_mem);

static mp_obj_t i2c_readfrom_mem_into(size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    mp_arg_val_t a[4];
    mp_arg_parse_all(n_args - 1, pos + 1, kw, 4, mem_args, a);
    i2c_obj_t *self = MP_OBJ_TO_PTR(pos[0]);
    int d = i2c_dev(self, a[0].u_int);
    uint8_t reg[2];
    size_t rl = mem_addr(reg, a[1].u_int, a[3].u_int);
    mp_buffer_info_t b;
    mp_get_buffer_raise(a[2].u_obj, &b, MP_BUFFER_WRITE);
    i2c_check(pf_py_i2c_xfer(d, reg, rl, b.buf, b.len));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(i2c_readfrom_mem_into_obj, 1, i2c_readfrom_mem_into);

static mp_obj_t i2c_writeto_mem(size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    mp_arg_val_t a[4];
    mp_arg_parse_all(n_args - 1, pos + 1, kw, 4, mem_args, a);
    i2c_obj_t *self = MP_OBJ_TO_PTR(pos[0]);
    int d = i2c_dev(self, a[0].u_int);
    mp_buffer_info_t b;
    mp_get_buffer_raise(a[2].u_obj, &b, MP_BUFFER_READ);
    uint8_t *w = m_new(uint8_t, b.len + 2);
    size_t rl = mem_addr(w, a[1].u_int, a[3].u_int);
    memcpy(w + rl, b.buf, b.len);
    int err = pf_py_i2c_xfer(d, w, rl + b.len, NULL, 0);
    m_del(uint8_t, w, b.len + 2);
    i2c_check(err);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(i2c_writeto_mem_obj, 1, i2c_writeto_mem);

static const mp_rom_map_elem_t i2c_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_scan), MP_ROM_PTR(&i2c_scan_obj)},
    {MP_ROM_QSTR(MP_QSTR_readfrom), MP_ROM_PTR(&i2c_readfrom_obj)},
    {MP_ROM_QSTR(MP_QSTR_readfrom_into), MP_ROM_PTR(&i2c_readfrom_into_obj)},
    {MP_ROM_QSTR(MP_QSTR_writeto), MP_ROM_PTR(&i2c_writeto_obj)},
    {MP_ROM_QSTR(MP_QSTR_readfrom_mem), MP_ROM_PTR(&i2c_readfrom_mem_obj)},
    {MP_ROM_QSTR(MP_QSTR_readfrom_mem_into), MP_ROM_PTR(&i2c_readfrom_mem_into_obj)},
    {MP_ROM_QSTR(MP_QSTR_writeto_mem), MP_ROM_PTR(&i2c_writeto_mem_obj)},
};
static MP_DEFINE_CONST_DICT(i2c_locals, i2c_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(machine_i2c_type, MP_QSTR_I2C, MP_TYPE_FLAG_NONE,
                                make_new, i2c_make_new, print, i2c_print, locals_dict, &i2c_locals);

/* ======================= machine.I2S ======================= */

#define I2S_RX     0
#define I2S_TX     1
#define I2S_MONO   0
#define I2S_STEREO 1

typedef struct {
    mp_obj_base_t base;
    bool tx, open;
} i2s_obj_t;

static mp_obj_t i2s_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args)
{
    enum { ARG_id, ARG_sck, ARG_ws, ARG_sd, ARG_mode, ARG_bits, ARG_format, ARG_rate, ARG_ibuf };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_id, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_sck, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_ws, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_sd, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_mode, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_bits, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 16}},
        {MP_QSTR_format, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_rate, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 16000}},
        {MP_QSTR_ibuf, MP_ARG_KW_ONLY | MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_map_t kw;
    mp_map_init_fixed_table(&kw, n_kw, args + n_args);
    mp_arg_parse_all(n_args, args, &kw, MP_ARRAY_SIZE(allowed), allowed, a);
    bool tx = a[ARG_mode].u_int == I2S_TX;
    if (pin_of(a[ARG_sck].u_obj) != 41 || pin_of(a[ARG_ws].u_obj) != 43 || pin_of(a[ARG_sd].u_obj) != (tx ? 42 : 46)) {
        mp_raise_ValueError(MP_ERROR_TEXT("the codec is on sck=41, ws=43, sd=42 (TX) / 46 (RX)"));
    }
    if (a[ARG_bits].u_int != 16) {
        mp_raise_ValueError(MP_ERROR_TEXT("bits=16 only"));
    }
    i2s_obj_t *self = mp_obj_malloc(i2s_obj_t, type);
    self->tx = tx;
    dev_check(pf_py_audio_open(tx, (uint32_t)a[ARG_rate].u_int, a[ARG_format].u_int == I2S_STEREO ? 2 : 1), "I2S");
    self->open = true;
    return MP_OBJ_FROM_PTR(self);
}

static mp_obj_t i2s_io(mp_obj_t self_in, mp_obj_t buf, bool tx)
{
    i2s_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (!self->open || self->tx != tx) {
        mp_raise_ValueError(tx ? MP_ERROR_TEXT("not an open TX I2S") : MP_ERROR_TEXT("not an open RX I2S"));
    }
    mp_buffer_info_t b;
    mp_get_buffer_raise(buf, &b, tx ? MP_BUFFER_READ : MP_BUFFER_WRITE);
    size_t done = 0;
    dev_check(pf_py_audio_io(tx, b.buf, b.len, &done), tx ? "I2S write" : "I2S read");
    return MP_OBJ_NEW_SMALL_INT(done);
}

static mp_obj_t i2s_write(mp_obj_t self_in, mp_obj_t buf) { return i2s_io(self_in, buf, true); }
static MP_DEFINE_CONST_FUN_OBJ_2(i2s_write_obj, i2s_write);
static mp_obj_t i2s_readinto(mp_obj_t self_in, mp_obj_t buf) { return i2s_io(self_in, buf, false); }
static MP_DEFINE_CONST_FUN_OBJ_2(i2s_readinto_obj, i2s_readinto);

static mp_obj_t i2s_deinit(mp_obj_t self_in)
{
    i2s_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->open) {
        pf_py_audio_close(self->tx);
        self->open = false;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(i2s_deinit_obj, i2s_deinit);

static const mp_rom_map_elem_t i2s_locals_table[] = {
    {MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&i2s_write_obj)},
    {MP_ROM_QSTR(MP_QSTR_readinto), MP_ROM_PTR(&i2s_readinto_obj)},
    {MP_ROM_QSTR(MP_QSTR_deinit), MP_ROM_PTR(&i2s_deinit_obj)},
    {MP_ROM_QSTR(MP_QSTR_RX), MP_ROM_INT(I2S_RX)},
    {MP_ROM_QSTR(MP_QSTR_TX), MP_ROM_INT(I2S_TX)},
    {MP_ROM_QSTR(MP_QSTR_MONO), MP_ROM_INT(I2S_MONO)},
    {MP_ROM_QSTR(MP_QSTR_STEREO), MP_ROM_INT(I2S_STEREO)},
};
static MP_DEFINE_CONST_DICT(i2s_locals, i2s_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(machine_i2s_type, MP_QSTR_I2S, MP_TYPE_FLAG_NONE,
                                make_new, i2s_make_new, locals_dict, &i2s_locals);

/* ======================= machine ======================= */

static const mp_rom_map_elem_t machine_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_machine)},
    {MP_ROM_QSTR(MP_QSTR_Pin), MP_ROM_PTR(&machine_pin_type)},
    {MP_ROM_QSTR(MP_QSTR_PWM), MP_ROM_PTR(&machine_pwm_type)},
    {MP_ROM_QSTR(MP_QSTR_ADC), MP_ROM_PTR(&machine_adc_type)},
    {MP_ROM_QSTR(MP_QSTR_I2C), MP_ROM_PTR(&machine_i2c_type)},
    {MP_ROM_QSTR(MP_QSTR_I2S), MP_ROM_PTR(&machine_i2s_type)},
};
static MP_DEFINE_CONST_DICT(machine_globals, machine_globals_table);
const mp_obj_module_t cide_machine_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&machine_globals,
};
MP_REGISTER_MODULE(MP_QSTR_machine, cide_machine_module);

/* ======================= lcd ======================= */

#define LCD_W 240
#define LCD_H 135

static mp_obj_t lcd_color565(mp_obj_t r, mp_obj_t g, mp_obj_t b)
{
    int c = ((mp_obj_get_int(r) & 0xF8) << 8) | ((mp_obj_get_int(g) & 0xFC) << 3) | ((mp_obj_get_int(b) & 0xFF) >> 3);
    return MP_OBJ_NEW_SMALL_INT(c);
}
static MP_DEFINE_CONST_FUN_OBJ_3(lcd_color565_obj, lcd_color565);

static mp_obj_t lcd_fill(mp_obj_t c)
{
    pf_py_lcd_fill(0, 0, LCD_W, LCD_H, mp_obj_get_int(c));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(lcd_fill_obj, lcd_fill);

static mp_obj_t lcd_pixel(mp_obj_t x, mp_obj_t y, mp_obj_t c)
{
    pf_py_lcd_fill(mp_obj_get_int(x), mp_obj_get_int(y), 1, 1, mp_obj_get_int(c));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(lcd_pixel_obj, lcd_pixel);

static mp_obj_t lcd_fill_rect(size_t n_args, const mp_obj_t *a)
{
    pf_py_lcd_fill(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), mp_obj_get_int(a[2]), mp_obj_get_int(a[3]),
                   mp_obj_get_int(a[4]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(lcd_fill_rect_obj, 5, 5, lcd_fill_rect);

static mp_obj_t lcd_rect(size_t n_args, const mp_obj_t *a)
{
    int x = mp_obj_get_int(a[0]), y = mp_obj_get_int(a[1]), w = mp_obj_get_int(a[2]), h = mp_obj_get_int(a[3]);
    int c = mp_obj_get_int(a[4]);
    pf_py_lcd_fill(x, y, w, 1, c);
    pf_py_lcd_fill(x, y + h - 1, w, 1, c);
    pf_py_lcd_fill(x, y, 1, h, c);
    pf_py_lcd_fill(x + w - 1, y, 1, h, c);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(lcd_rect_obj, 5, 5, lcd_rect);

static mp_obj_t lcd_hline(size_t n_args, const mp_obj_t *a)
{
    pf_py_lcd_fill(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), mp_obj_get_int(a[2]), 1, mp_obj_get_int(a[3]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(lcd_hline_obj, 4, 4, lcd_hline);

static mp_obj_t lcd_vline(size_t n_args, const mp_obj_t *a)
{
    pf_py_lcd_fill(mp_obj_get_int(a[0]), mp_obj_get_int(a[1]), 1, mp_obj_get_int(a[2]), mp_obj_get_int(a[3]));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(lcd_vline_obj, 4, 4, lcd_vline);

/* Bresenham, drawn as runs so a flat line is one rectangle */
static mp_obj_t lcd_line(size_t n_args, const mp_obj_t *a)
{
    int x0 = mp_obj_get_int(a[0]), y0 = mp_obj_get_int(a[1]), x1 = mp_obj_get_int(a[2]), y1 = mp_obj_get_int(a[3]);
    int c = mp_obj_get_int(a[4]);
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    while (1) {
        pf_py_lcd_fill(x0, y0, 1, 1, c);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(lcd_line_obj, 5, 5, lcd_line);

/* text(s, x, y, fg=WHITE, bg=BLACK, font=0) */
static mp_obj_t lcd_text(size_t n_args, const mp_obj_t *pos, mp_map_t *kw)
{
    enum { ARG_s, ARG_x, ARG_y, ARG_fg, ARG_bg, ARG_font };
    static const mp_arg_t allowed[] = {
        {MP_QSTR_s, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_rom_obj = MP_ROM_NONE}},
        {MP_QSTR_x, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_y, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0}},
        {MP_QSTR_fg, MP_ARG_INT, {.u_int = 0xFFFF}},
        {MP_QSTR_bg, MP_ARG_INT, {.u_int = 0x0000}},
        {MP_QSTR_font, MP_ARG_INT, {.u_int = 0}},
    };
    mp_arg_val_t a[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos, kw, MP_ARRAY_SIZE(allowed), allowed, a);
    mp_obj_t so = a[ARG_s].u_obj;
    if (!mp_obj_is_str(so)) {
        so = mp_obj_str_make_new(&mp_type_str, 1, 0, &so);       /* str(x) */
    }
    const char *s = mp_obj_str_get_str(so);
    pf_py_lcd_text(a[ARG_x].u_int, a[ARG_y].u_int, s, a[ARG_fg].u_int, a[ARG_bg].u_int, a[ARG_font].u_int);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(lcd_text_obj, 3, lcd_text);

/* blit_buffer(buf, x, y, w, h): RGB565 pixels as framebuf.RGB565 keeps them */
static mp_obj_t lcd_blit_buffer(size_t n_args, const mp_obj_t *a)
{
    mp_buffer_info_t b;
    mp_get_buffer_raise(a[0], &b, MP_BUFFER_READ);
    int x = mp_obj_get_int(a[1]), y = mp_obj_get_int(a[2]), w = mp_obj_get_int(a[3]), h = mp_obj_get_int(a[4]);
    if (w <= 0 || h <= 0 || b.len < (size_t)w * h * 2) {
        mp_raise_ValueError(MP_ERROR_TEXT("buffer smaller than w * h * 2 bytes"));
    }
    dev_check(pf_py_lcd_blit(x, y, w, h, b.buf), "lcd.blit_buffer (inside 240 x 135?)");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(lcd_blit_buffer_obj, 5, 5, lcd_blit_buffer);

static mp_obj_t lcd_brightness(mp_obj_t pct)
{
    pf_py_lcd_brightness(mp_obj_get_int(pct));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(lcd_brightness_obj, lcd_brightness);

static const mp_rom_map_elem_t lcd_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_lcd)},
    {MP_ROM_QSTR(MP_QSTR_WIDTH), MP_ROM_INT(LCD_W)},
    {MP_ROM_QSTR(MP_QSTR_HEIGHT), MP_ROM_INT(LCD_H)},
    {MP_ROM_QSTR(MP_QSTR_color565), MP_ROM_PTR(&lcd_color565_obj)},
    {MP_ROM_QSTR(MP_QSTR_fill), MP_ROM_PTR(&lcd_fill_obj)},
    {MP_ROM_QSTR(MP_QSTR_pixel), MP_ROM_PTR(&lcd_pixel_obj)},
    {MP_ROM_QSTR(MP_QSTR_fill_rect), MP_ROM_PTR(&lcd_fill_rect_obj)},
    {MP_ROM_QSTR(MP_QSTR_rect), MP_ROM_PTR(&lcd_rect_obj)},
    {MP_ROM_QSTR(MP_QSTR_hline), MP_ROM_PTR(&lcd_hline_obj)},
    {MP_ROM_QSTR(MP_QSTR_vline), MP_ROM_PTR(&lcd_vline_obj)},
    {MP_ROM_QSTR(MP_QSTR_line), MP_ROM_PTR(&lcd_line_obj)},
    {MP_ROM_QSTR(MP_QSTR_text), MP_ROM_PTR(&lcd_text_obj)},
    {MP_ROM_QSTR(MP_QSTR_blit_buffer), MP_ROM_PTR(&lcd_blit_buffer_obj)},
    {MP_ROM_QSTR(MP_QSTR_brightness), MP_ROM_PTR(&lcd_brightness_obj)},
    {MP_ROM_QSTR(MP_QSTR_BLACK), MP_ROM_INT(0x0000)},
    {MP_ROM_QSTR(MP_QSTR_WHITE), MP_ROM_INT(0xFFFF)},
    {MP_ROM_QSTR(MP_QSTR_RED), MP_ROM_INT(0xF800)},
    {MP_ROM_QSTR(MP_QSTR_GREEN), MP_ROM_INT(0x07E0)},
    {MP_ROM_QSTR(MP_QSTR_BLUE), MP_ROM_INT(0x001F)},
    {MP_ROM_QSTR(MP_QSTR_YELLOW), MP_ROM_INT(0xFFE0)},
    {MP_ROM_QSTR(MP_QSTR_CYAN), MP_ROM_INT(0x07FF)},
    {MP_ROM_QSTR(MP_QSTR_MAGENTA), MP_ROM_INT(0xF81F)},
};
static MP_DEFINE_CONST_DICT(lcd_globals, lcd_globals_table);
const mp_obj_module_t cide_lcd_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&lcd_globals,
};
MP_REGISTER_MODULE(MP_QSTR_lcd, cide_lcd_module);

/* ======================= cardputer ======================= */

/* read_key(timeout_ms=0) -> None or (key, pressed, mods); key is a character code or KEY_* */
static mp_obj_t cp_read_key(size_t n_args, const mp_obj_t *args)
{
    int to = n_args ? mp_obj_get_int(args[0]) : 0;
    int key, mods, row, col;
    bool pressed;
    if (!pf_py_key(to, &key, &mods, &row, &col, &pressed)) {
        return mp_const_none;
    }
    mp_obj_t t[3] = {MP_OBJ_NEW_SMALL_INT(key), mp_obj_new_bool(pressed), MP_OBJ_NEW_SMALL_INT(mods)};
    return mp_obj_new_tuple(3, t);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(cp_read_key_obj, 0, 1, cp_read_key);

static mp_obj_t cp_keyboard_init(void)
{
    pf_py_kbd_raw();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(cp_keyboard_init_obj, cp_keyboard_init);

static mp_obj_t cp_imu_init(void)
{
    dev_check(pf_py_imu_init(), "imu_init");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(cp_imu_init_obj, cp_imu_init);

static mp_obj_t cp_speaker_volume(mp_obj_t pct)
{
    dev_check(pf_py_audio_volume(mp_obj_get_int(pct)), "speaker_volume (open an I2S TX first)");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(cp_speaker_volume_obj, cp_speaker_volume);

static mp_obj_t cp_volume(void)
{
    return mp_obj_new_int(pf_py_audio_master());
}
static MP_DEFINE_CONST_FUN_OBJ_0(cp_volume_obj, cp_volume);

static mp_obj_t cp_mic_gain(mp_obj_t db)
{
    dev_check(pf_py_audio_gain(mp_obj_get_int(db)), "mic_gain (open an I2S RX first)");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(cp_mic_gain_obj, cp_mic_gain);

static const mp_rom_map_elem_t cp_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_cardputer)},
    {MP_ROM_QSTR(MP_QSTR_read_key), MP_ROM_PTR(&cp_read_key_obj)},
    {MP_ROM_QSTR(MP_QSTR_keyboard_init), MP_ROM_PTR(&cp_keyboard_init_obj)},
    {MP_ROM_QSTR(MP_QSTR_imu_init), MP_ROM_PTR(&cp_imu_init_obj)},
    {MP_ROM_QSTR(MP_QSTR_speaker_volume), MP_ROM_PTR(&cp_speaker_volume_obj)},
    {MP_ROM_QSTR(MP_QSTR_volume), MP_ROM_PTR(&cp_volume_obj)},
    {MP_ROM_QSTR(MP_QSTR_mic_gain), MP_ROM_PTR(&cp_mic_gain_obj)},
    /* pins and addresses */
    {MP_ROM_QSTR(MP_QSTR_BUTTON_G0), MP_ROM_INT(0)},
    {MP_ROM_QSTR(MP_QSTR_BACKLIGHT), MP_ROM_INT(38)},
    {MP_ROM_QSTR(MP_QSTR_IR_TX), MP_ROM_INT(44)},
    {MP_ROM_QSTR(MP_QSTR_BATTERY_ADC), MP_ROM_INT(10)},
    {MP_ROM_QSTR(MP_QSTR_I2S_SCK), MP_ROM_INT(41)},
    {MP_ROM_QSTR(MP_QSTR_I2S_WS), MP_ROM_INT(43)},
    {MP_ROM_QSTR(MP_QSTR_I2S_SPEAKER), MP_ROM_INT(42)},
    {MP_ROM_QSTR(MP_QSTR_I2S_MIC), MP_ROM_INT(46)},
    {MP_ROM_QSTR(MP_QSTR_KEYBOARD_ADDR), MP_ROM_INT(0x34)},
    {MP_ROM_QSTR(MP_QSTR_CODEC_ADDR), MP_ROM_INT(0x18)},
    {MP_ROM_QSTR(MP_QSTR_IMU_ADDR), MP_ROM_INT(0x69)},
    /* keys beside ASCII (read_key) */
    {MP_ROM_QSTR(MP_QSTR_KEY_BACKSPACE), MP_ROM_INT(0x08)},
    {MP_ROM_QSTR(MP_QSTR_KEY_TAB), MP_ROM_INT(0x09)},
    {MP_ROM_QSTR(MP_QSTR_KEY_ENTER), MP_ROM_INT(0x0A)},
    {MP_ROM_QSTR(MP_QSTR_KEY_ESC), MP_ROM_INT(0x1B)},
    {MP_ROM_QSTR(MP_QSTR_KEY_DELETE), MP_ROM_INT(0x7F)},
    {MP_ROM_QSTR(MP_QSTR_KEY_UP), MP_ROM_INT(0x100)},
    {MP_ROM_QSTR(MP_QSTR_KEY_DOWN), MP_ROM_INT(0x101)},
    {MP_ROM_QSTR(MP_QSTR_KEY_LEFT), MP_ROM_INT(0x102)},
    {MP_ROM_QSTR(MP_QSTR_KEY_RIGHT), MP_ROM_INT(0x103)},
    {MP_ROM_QSTR(MP_QSTR_KEY_F1), MP_ROM_INT(0x110)},
    {MP_ROM_QSTR(MP_QSTR_MOD_SHIFT), MP_ROM_INT(0x01)},
    {MP_ROM_QSTR(MP_QSTR_MOD_FN), MP_ROM_INT(0x02)},
    {MP_ROM_QSTR(MP_QSTR_MOD_CTRL), MP_ROM_INT(0x04)},
    {MP_ROM_QSTR(MP_QSTR_MOD_ALT), MP_ROM_INT(0x08)},
    {MP_ROM_QSTR(MP_QSTR_MOD_OPT), MP_ROM_INT(0x10)},
};
static MP_DEFINE_CONST_DICT(cp_globals, cp_globals_table);
const mp_obj_module_t cide_cardputer_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&cp_globals,
};
MP_REGISTER_MODULE(MP_QSTR_cardputer, cide_cardputer_module);

/* the module-level PWM bookkeeping starts over with every app */
void pf_py_dev_reset(void)
{
    s_pwm_ch = 0;
    memset(s_tm_freq, 0, sizeof(s_tm_freq));
    memset(s_tm_bits, 0, sizeof(s_tm_bits));
    memset(s_tm_users, 0, sizeof(s_tm_users));
}
