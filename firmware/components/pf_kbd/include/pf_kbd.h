#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Key codes: printable ASCII as is, plus these. */
enum {
    PF_KEY_NONE      = 0,
    PF_KEY_BACKSPACE = 0x08,
    PF_KEY_TAB       = 0x09,
    PF_KEY_ENTER     = 0x0A,
    PF_KEY_ESC       = 0x1B,
    PF_KEY_DELETE    = 0x7F,
    PF_KEY_UP        = 0x100,
    PF_KEY_DOWN,
    PF_KEY_LEFT,
    PF_KEY_RIGHT,
    PF_KEY_F1        = 0x110,   /* .. PF_KEY_F12 = 0x11B */
    PF_KEY_G0        = 0x120,   /* the G0 side button */
    PF_KEY_REDRAW    = 0x130,   /* not a key: "draw the whole screen again" (the WebIDE's Screen view started) */
    PF_KEY_NOTICE    = 0x131,   /* not a key, never returned: volume / brightness changed (pf_kbd_set_notice) */
};

#define PF_MOD_SHIFT 0x01
#define PF_MOD_FN    0x02
#define PF_MOD_CTRL  0x04
#define PF_MOD_ALT   0x08
#define PF_MOD_OPT   0x10

typedef struct {
    uint16_t key;      /* PF_KEY_* or ASCII */
    uint8_t  mods;     /* PF_MOD_* held when the key went down */
    uint8_t  row, col; /* position on the 4x14 Cardputer grid */
    uint8_t  pressed;  /* 1 down, 0 up (ups only reach apps: pf_kbd_app_get) */
} pf_key_t;

/* who reads the keyboard while an app runs (pf_kbd_app_mode) */
#define PF_KBD_APP_OFF  0   /* the UI, as usual */
#define PF_KBD_APP_KEYS 1   /* keys (presses and releases) go to pf_kbd_app_get; G0 and Esc stay with the UI */
#define PF_KBD_APP_RAW  2   /* the app reads the TCA8418 itself over I2C; only G0 is read here */

/**
 * Start the keyboard: TCA8418 on the internal I2C bus (0x34), interrupt on
 * G11, plus the G0 button. Key presses are queued; releases are not.
 */
esp_err_t pf_kbd_init(i2c_master_bus_handle_t bus);

/** Wait up to @p wait ticks for the next key press. */
bool pf_kbd_get(pf_key_t *out, TickType_t wait);
/** Like pf_kbd_get, and also returns PF_KEY_REDRAW (for screens that can draw themselves again). */
bool pf_kbd_get_any(pf_key_t *out, TickType_t wait);

/** Drop any queued key presses. */
void pf_kbd_flush(void);

/** Before deep sleep: stop reading keys and clear the controller so its INT line idles high. */
void pf_kbd_prepare_sleep(void);

/** Is G0 currently held down? */
bool pf_kbd_g0_down(void);
/** Apps: route the keyboard (PF_KBD_APP_*); back to OFF re-initialises the chip after RAW. */
void pf_kbd_app_mode(int mode);
/** Apps in PF_KBD_APP_KEYS: the next key event. */
bool pf_kbd_app_get(pf_key_t *out, TickType_t wait);
/* PF_KBD_APP_RAW: a TCA8418 event byte the app read from the chip itself. An Esc press
 * still reaches the UI (pf_kbd_get gets PF_KEY_ESC), so an app can always be stopped. */
void pf_kbd_raw_event(uint8_t ev);
/** A key from elsewhere (the WebIDE's Screen view): goes where a real press would; an app
 *  in PF_KBD_APP_KEYS gets a press and a release. Returns false if it was dropped. */
bool pf_kbd_inject(uint16_t key, uint8_t mods);
/** Fn+[ / Fn+] change the speaker volume (pf_volume_step) and Opt+[ / Opt+] the screen
 *  brightness (pf_power_bright_step) wherever you are; then fn(PF_NOTICE_*) runs in the task
 *  reading the UI keys (pf_kbd_get / pf_kbd_get_any), which see a timeout. */
#define PF_NOTICE_VOLUME     1
#define PF_NOTICE_BRIGHTNESS 2
void pf_kbd_set_notice(void (*fn)(int what));
/** Keyboard Mode: Opt+[ / Opt+] are the computer's (Cmd/Win+[ ]), not brightness. */
void pf_kbd_keyboard_mode(bool on);

#ifdef __cplusplus
}
#endif
