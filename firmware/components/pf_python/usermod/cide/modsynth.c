/*
 * synth: the synthesizer for Python apps (pf_appapi_synth.c underneath, shared with C apps).
 *
 *   import synth
 *   synth.instrument("epiano")          # built-in: epiano organ bass lead pad pluck bell chip strings brass,
 *                                       # or a sound saved in the Synth app
 *   synth.play("T120 C4 E4 G4 C5:2")    # music text; returns at once
 *   synth.wait()                        # until it ends
 *   synth.note_on("C4"); synth.note_off("C4")   # or MIDI numbers (60 = C4)
 *   synth.set("cutoff", 1200)           # turn a knob
 *   synth.play_file("melody-0001")      # a melody recorded in the Synth app
 */
#include <string.h>
#include "py/runtime.h"
#include "py/obj.h"
#include "pf_py_dev.h"
#include "pf_py_hw.h"

/* pf_appapi_synth.c and pf_synth.c (no ESP-IDF headers here: the qstr scan runs on a computer) */
#define ESP_OK              0
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_NOT_FOUND   0x105
typedef int esp_err_t;
esp_err_t pf_app_synth_instrument(const char *name);
esp_err_t pf_app_synth_set(const char *key, float v);
esp_err_t pf_app_synth_play(const char *music, char *errmsg, size_t n);
esp_err_t pf_app_synth_play_file(const char *name, char *errmsg, size_t n);
bool pf_app_synth_playing(void);
void pf_app_synth_note_on(int note, int velocity);
void pf_app_synth_note_off(int note);
void pf_app_synth_stop(void);
int pf_synth_note_num(const char *name);

static void check(esp_err_t err, const char *what)
{
    if (err == ESP_ERR_NOT_FOUND) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("synth: no %s"), what);
    } else if (err != ESP_OK) {
        mp_raise_msg(&mp_type_OSError, MP_ERROR_TEXT("synth: the speaker did not start"));
    }
}

/* 60, or "C4" */
static int note_of(mp_obj_t o)
{
    if (mp_obj_is_str(o)) {
        int n = pf_synth_note_num(mp_obj_str_get_str(o));
        if (n < 0) {
            mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("not a note: %s"), mp_obj_str_get_str(o));
        }
        return n;
    }
    int n = mp_obj_get_int(o);
    if (n < 0 || n > 127) {
        mp_raise_ValueError(MP_ERROR_TEXT("note 0..127"));
    }
    return n;
}

static mp_obj_t synth_instrument(mp_obj_t name)
{
    check(pf_app_synth_instrument(mp_obj_str_get_str(name)), "sound with that name");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(synth_instrument_obj, synth_instrument);

static mp_obj_t synth_set(mp_obj_t key, mp_obj_t v)
{
    esp_err_t err = pf_app_synth_set(mp_obj_str_get_str(key), mp_obj_get_float(v));
    if (err == ESP_ERR_INVALID_ARG) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("synth: no knob %s"), mp_obj_str_get_str(key));
    }
    check(err, "");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(synth_set_obj, synth_set);

static mp_obj_t synth_play(mp_obj_t music)
{
    char err[64];
    esp_err_t e = pf_app_synth_play(mp_obj_str_get_str(music), err, sizeof(err));
    if (e == ESP_ERR_INVALID_ARG) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("synth.play: %s"), err);
    }
    check(e, "");
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(synth_play_obj, synth_play);

static mp_obj_t synth_play_file(mp_obj_t name)
{
    char err[64];
    esp_err_t e = pf_app_synth_play_file(mp_obj_str_get_str(name), err, sizeof(err));
    if (e != ESP_OK) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("synth.play_file: %s"), err);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(synth_play_file_obj, synth_play_file);

static mp_obj_t synth_playing(void)
{
    return mp_obj_new_bool(pf_app_synth_playing());
}
static MP_DEFINE_CONST_FUN_OBJ_0(synth_playing_obj, synth_playing);

static mp_obj_t synth_wait(void)
{
    while (pf_app_synth_playing()) {
        pf_py_delay_ms(20);
        mp_handle_pending(true);        /* Stop / Ctrl+C */
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(synth_wait_obj, synth_wait);

static mp_obj_t synth_note_on(size_t n, const mp_obj_t *args)
{
    int vel = n > 1 ? mp_obj_get_int(args[1]) : 100;
    pf_app_synth_note_on(note_of(args[0]), vel < 1 ? 1 : vel > 127 ? 127 : vel);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(synth_note_on_obj, 1, 2, synth_note_on);

static mp_obj_t synth_note_off(mp_obj_t note)
{
    pf_app_synth_note_off(note_of(note));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(synth_note_off_obj, synth_note_off);

static mp_obj_t synth_stop(void)
{
    pf_app_synth_stop();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(synth_stop_obj, synth_stop);

static mp_obj_t synth_note(mp_obj_t name)
{
    return MP_OBJ_NEW_SMALL_INT(note_of(name));
}
static MP_DEFINE_CONST_FUN_OBJ_1(synth_note_obj, synth_note);

static const mp_rom_map_elem_t synth_globals_table[] = {
    {MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_synth)},
    {MP_ROM_QSTR(MP_QSTR_instrument), MP_ROM_PTR(&synth_instrument_obj)},
    {MP_ROM_QSTR(MP_QSTR_set), MP_ROM_PTR(&synth_set_obj)},
    {MP_ROM_QSTR(MP_QSTR_play), MP_ROM_PTR(&synth_play_obj)},
    {MP_ROM_QSTR(MP_QSTR_play_file), MP_ROM_PTR(&synth_play_file_obj)},
    {MP_ROM_QSTR(MP_QSTR_playing), MP_ROM_PTR(&synth_playing_obj)},
    {MP_ROM_QSTR(MP_QSTR_wait), MP_ROM_PTR(&synth_wait_obj)},
    {MP_ROM_QSTR(MP_QSTR_note_on), MP_ROM_PTR(&synth_note_on_obj)},
    {MP_ROM_QSTR(MP_QSTR_note_off), MP_ROM_PTR(&synth_note_off_obj)},
    {MP_ROM_QSTR(MP_QSTR_stop), MP_ROM_PTR(&synth_stop_obj)},
    {MP_ROM_QSTR(MP_QSTR_note), MP_ROM_PTR(&synth_note_obj)},
};
static MP_DEFINE_CONST_DICT(synth_globals, synth_globals_table);

const mp_obj_module_t cide_synth_module = {
    .base = {&mp_type_module},
    .globals = (mp_obj_dict_t *)&synth_globals,
};
MP_REGISTER_MODULE(MP_QSTR_synth, cide_synth_module);
