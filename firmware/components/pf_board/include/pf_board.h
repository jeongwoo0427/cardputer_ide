#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "sd_protocol_types.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "driver/i2c_master.h"

/** The internal I2C bus (keyboard, codec, IMU). Created on first use. */
i2c_master_bus_handle_t pf_board_i2c_bus(void);

/**
 * Probe every 7-bit address on the internal I2C bus.
 *
 * @param found  output array of responding addresses
 * @param max    size of @p found
 * @return number of responding devices, or -1 if the bus could not be created
 */
int pf_board_i2c_scan(uint8_t *found, int max);

typedef struct {
    bool     mounted;
    uint64_t size_bytes;
    int      root_entries;
    char     name[8];
} pf_sd_info_t;

/** Mount the microSD card at /sdcard (read/write). Never formats. */
esp_err_t pf_board_sd_mount(pf_sd_info_t *info);

/** USB drive mode: unmount FAT from /sdcard and open the card for raw sector access.
 *  NULL if there is no card. */
sdmmc_card_t *pf_board_sd_raw_open(void);
/** Close the raw card and mount FAT at /sdcard again. */
esp_err_t pf_board_sd_raw_close(void);

typedef struct {
    bool present;      /* a cell is connected (voltage looks sane) */
    int  mv;           /* battery voltage */
    int  pct;          /* 0..100, estimated from the voltage */
    bool usb;          /* USB host / power seen */
    bool charging;     /* on USB and not full yet */
} pf_battery_t;

/** Battery state (cached for 2 s; safe from any task). */
void pf_board_battery(pf_battery_t *out);

/** How to tell whether a USB host is connected (set by the USB code). */
void pf_board_set_usb_probe(bool (*fn)(void));

/* ---- display backlight + idle (pf_idle.c) ---- */
typedef struct {
    uint8_t  bright;       /* backlight %, normal */
    uint8_t  dim_bright;   /* backlight % when dimmed */
    uint16_t t_dim;        /* seconds without a key until dim (0 = never) */
    uint16_t t_off;        /* ... until the backlight goes off */
    uint16_t t_sleep;      /* ... until deep sleep (a key or G0 wakes = reboot) */
} pf_power_cfg_t;

/** Take over the backlight (after NVS and the LCD are up) and start the idle timer. */
void pf_power_start(void);
/** A key was pressed. Returns true if the screen was off (that key only wakes it). */
bool pf_power_activity(void);
/** Screen on now (an app starts, or an app finished and may have taken GPIO38). */
void pf_power_wake(void);
void pf_power_get(pf_power_cfg_t *out);
/** Save (NVS "cide") and apply. */
void pf_power_set(const pf_power_cfg_t *cfg);
/** Show a brightness for a moment without saving (slider preview). */
void pf_power_preview(int pct);
/** Screen brightness one step (10 %) up (dir > 0) or down, 10..100, saved; returns it. */
int pf_power_bright_step(int dir);
/** No deep sleep while held (the screen still dims): WebIDE mode, a Clock timer... Counted:
 *  every pf_power_hold(true) needs its pf_power_hold(false). */
/** Millivolts on another ADC1 pin (Grove G1 / G2), shared with the battery reader. */
esp_err_t pf_board_adc_mv(int gpio, int *mv);
/** Apps: one raw ADC1 reading of channel ch (0-9 = GPIO1-10) at this attenuation
 *  (adc_atten_t value), and its calibrated mV. */
esp_err_t pf_board_adc_raw(int ch, int atten, int *raw);
esp_err_t pf_board_adc_cal(int ch, int atten, int raw, int *mv);
void pf_power_hold(bool on);
/** Apps: keep the screen on while an app draws (no dim / off), and its brightness
 *  (0 = backlight off, < 0 = back to the user's setting). */
void pf_power_keep_on(bool on);
void pf_power_app_brightness(int pct);          /* true: no deep sleep (WebIDE mode) */
/** esp_timer time of the last key press or IDE action. */
int64_t pf_power_last_activity_us(void);
/** 0 on, 1 dimmed, 2 off */
int pf_power_state(void);
/** Called right before deep sleep (stop Wi-Fi, clear the keyboard, LCD off). */
void pf_power_set_pre_sleep(void (*fn)(void));
/** Deep sleep in about half a second. */
void pf_power_sleep_now(void);
/** Backlight off now (like the screen-off timeout); the next key turns it back on. */
void pf_power_screen_off(void);
/** Screen turned off with G0: keys are ignored until G0 turns it back on. */
bool pf_power_locked(void);
/** Run fn about every period_ms on the power task (one shared task instead of a task
 *  per watcher). fn must return quickly. Up to 4. */
void pf_board_add_poll(void (*fn)(void), int period_ms);

/* ---- speaker volume: one level for every sound (pf_volume.c) ---- */
/** Load the level from NVS (after NVS is up). */
void pf_volume_init(void);
/** 0..100 in steps of 10; 0 = muted. */
int pf_volume_get(void);
void pf_volume_set(int pct);
/** One step (10) up (dir > 0) or down. */
void pf_volume_step(int dir);
/** Mute, or back to the level before. */
void pf_volume_mute(bool on);
/** When the level last changed (esp_timer time, 0 = not since boot). */
int64_t pf_volume_changed_us(void);
/** fn runs (in the task that changed it) after every change: write the codec again. */
void pf_volume_listen(void (*fn)(void));
/** The ES8311 DAC volume register (0x32) for the level, scaled by scale_pct (an app's own
 *  speaker_volume, 100 = the level). alarm: still sounds when muted (the level before). */
uint8_t pf_volume_reg(int scale_pct, bool alarm);

/** Called when the screen goes on (0), dim (1) or off (2). */
void pf_power_set_state_cb(void (*fn)(int state));

/* ---- tasks: how much stack each one has left (for tuning stack sizes) ---- */
typedef struct {
    char     name[16];
    uint32_t stack_free;    /* the least free stack it ever had, bytes */
    uint8_t  prio;
    int8_t   core;          /* 0, 1, or -1 = either */
} pf_task_stat_t;
/** Fill out[] (sorted by stack_free, smallest first); returns the count. */
int pf_board_task_stats(pf_task_stat_t *out, int max);

/* ---- app arena: one contiguous block reserved at boot for the running app ---- */
#define PF_ARENA_SIZE (72 * 1024)   /* 1 wasm page (64 KB) + WAMR's extra, or the Python GC heap */
/** Reserve the block (call early in boot, before networking). */
void pf_arena_init(void);
/** The block if it is free and size fits, else NULL. */
void *pf_arena_take(size_t size);
bool pf_arena_owns(const void *p);
bool pf_arena_available(size_t size);
void pf_arena_give(void *p);

#ifdef __cplusplus
}
#endif
