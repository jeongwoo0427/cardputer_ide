/*
 * Shared pieces of the on-device menu (ui.c and the screens in ui_*.c).
 * Include after the system headers: the short helper names are macros.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "pf_kbd.h"
#include "pf_ui.h"
#include "ui.h"

#define ROW_TITLE  0
#define ROW_FIRST  1
#define LIST_ROWS  8
#define ROW_STATUS 9
#define ROW_HINT   10

/* One palette for every screen, taken from the home screen */
#define C_BG       PF_RGB(16, 18, 26)
#define C_FG       PF_RGB(220, 224, 232)
#define C_DIM      PF_RGB(110, 116, 132)
#define C_SEL_BG   PF_RGB(44, 50, 70)      /* selected row */
#define C_ACCENT   PF_ORANGE                /* title text, selection marker */
#define C_FIELD    PF_RGB(34, 38, 52)       /* text input */
#define C_BAR      PF_BAR
#define C_OK       PF_RGB(110, 220, 130)
#define C_ERR      PF_RGB(255, 105, 95)
#define C_WARN     PF_RGB(255, 200, 80)
#define C_INFO     PF_RGB(120, 200, 255)
#define C_TILE     PF_RGB(30, 34, 48)       /* button face */
#define C_TILE_ON  PF_RGB(52, 38, 28)       /* selected button face */
#define C_TILE_EDGE PF_RGB(60, 66, 86)

static inline bool k_up(const pf_key_t *k)    { return k->key == PF_KEY_UP || k->key == ';'; }
static inline bool k_down(const pf_key_t *k)  { return k->key == PF_KEY_DOWN || k->key == '.'; }
static inline bool k_left(const pf_key_t *k)  { return k->key == PF_KEY_LEFT || k->key == ','; }
static inline bool k_right(const pf_key_t *k) { return k->key == PF_KEY_RIGHT || k->key == '/'; }
static inline bool k_enter(const pf_key_t *k) { return k->key == PF_KEY_ENTER; }
static inline bool k_back(const pf_key_t *k)
{
    return k->key == PF_KEY_ESC || k->key == '`' || k->key == PF_KEY_BACKSPACE || k->key == PF_KEY_G0;
}

/* list items: LIST_SEC = section heading (dim, never selected),
 * LIST_INFO = information line (dim, never selected) */
#define LIST_SEC '\x01'
#define LIST_INFO '\x02'
#define LIST_DIM  '\x03'    /* selectable, drawn dim (system files) */

typedef void (*status_fn)(void);
/* keys list_menu does not use itself: return true to leave list_menu with *ret;
 * may move *sel. Set right before one list_menu call. */
typedef bool (*list_key_fn)(const pf_key_t *k, int *sel, int *ret);
void ui_list_key_hook(list_key_fn fn);
/* next list_menu only: call its refresh this often (default 1000 ms) */
void ui_list_refresh_ms(int ms);
/* after list_menu picked a "< value >" row: +1 (Enter or right) or -1 (left) */
int ui_list_dir(void);
/* step i by d through 0..n-1, wrapping */
static inline int ui_wrap(int i, int d, int n) { return ((i + d) % n + n) % n; }
/* the next list_menu reads its item count from *n on every redraw (a list that grows) */
void ui_list_count_ptr(int *n);

#define title       ui_title
#define hint        ui_hint
#define status      ui_status
#define clear_body  ui_clear_body
#define message     ui_message
#define list_menu   ui_list_menu
#define confirm     ui_confirm
#define text_input  ui_text_input
#define info_screen ui_info_screen
#define run_app     ui_run_app
#define draw_sys_icons ui_draw_sys_icons

void title(const char *t);
void hint(const char *t);
void status(uint16_t color, const char *t);
void clear_body(void);
void message(const char *ttl, const char *const lines[], int n, uint16_t color);
int list_menu(const char *ttl, const char *const items[], int n, int *sel, const char *hint_text, status_fn refresh);
bool confirm(const char *ttl, const char *q1, const char *q2);
bool text_input(const char *ttl, const char *prompt, char *buf, size_t max, bool secret);
#define INFO_MAX 24
void info_screen(const char *ttl, void (*fill)(char lines[][PF_UI_COLS + 1], int *n));
void run_app(const char *app);
void draw_sys_icons(bool force);
void ui_list_dirty(void);                 /* a refresh callback changed the rows */

/*
 * Row text by the button rules (fits a list row, 28 columns):
 *   ROW_GO   "Label            value >"   opens a screen or does something
 *   ROW_PICK "Label          < value >"   Enter steps through the values
 */
enum { ROW_GO, ROW_PICK };
void ui_row(char *out, size_t n, int kind, const char *label, const char *value);

/* Buttons drawn as rounded faces (selected: orange edge, warmer face), with an
 * optional 16x16 icon scaled to isize and centred at (x + w/2, y + icon_dy). */
typedef struct {
    int x, y, w, h;
    bool sel;
    const uint16_t *icon;
    int isize, icon_dy;
    int icon_dx;               /* 0: centred; else icon centre this far from the left edge */
} ui_btn_t;
/* Render the band [y, y+h) to C_BG with these buttons on it (no flicker). */
void ui_buttons_render(int y, int h, const ui_btn_t *b, int n);
static inline uint16_t ui_btn_face(bool sel) { return sel ? C_TILE_ON : C_TILE; }

/* screens in other files */
void files_screen(void);
void files_open(const char *dir);
bool ui_edit_file(const char *path);       /* vim-style editor; false if it could not open */
void tools_screen(void);
void tools_wifi_screen(void);             /* Network > Diagnostics */
void keyboard_mode_screen(void);          /* ui_keyboard.c */
void remote_screen(void);                 /* ui_remote.c */
void calc_screen_home(void);              /* ui_calc.c */
void python_screen(void);                 /* ui_python.c: the Python REPL */
void python_attach(void);                 /* the REPL the WebIDE started, on this screen */
/* time zone (ui_time.c): applied at boot, chosen in Settings; clock from the network */
void ui_time_init(void);
void ui_tz_name(char *out, size_t n);
void ui_tz_step(int dir);
int ui_tz_min(void);                       /* minutes east of UTC */
void clock_screen(void);                  /* ui_clock.c */
void sysmon_screen(void);
float ui_chip_temp(void);                  /* the ESP32-S3 inside, degrees C (-100: no reading) */
void logger_screen(void);                 /* ui_logger.c */
void synth_screen(void);                  /* ui_synth.c */
void messenger_screen(void);              /* ui_messenger.c */
void music_screen(void);                  /* ui_music.c: CardputerIDE/music */
void music_play_file(const char *path);   /* an .mp3 / .wav opened in Files: its folder, from it */
void autostart_screen(void);
void ui_autostart_name(char *out, size_t n);   /* "" = off */
void ui_autostart_boot(void);              /* called once at boot */
void ui_sysmon_start(void);                /* battery history sampling */
void usb_drive_screen(void);

const ui_ctx_t *ui_ctx(void);
