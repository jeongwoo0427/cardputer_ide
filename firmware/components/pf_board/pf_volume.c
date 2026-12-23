/*
 * The speaker's one volume, for everything that plays sound (pf_board.h, pf_volume_*).
 *
 * Level 0..100 in steps of 10; 0 is mute. Kept in NVS (cide / "vol", plus "vol_last",
 * the level before mute), saved a moment after the last change. The codec's DAC volume
 * register (ES8311 0x32) is 0.5 dB a step, 0xBF = 0 dB; the level maps onto the top
 * 45 dB of it, so each step of 10 is about as loud a change as the next.
 * Whoever has the speaker open listens (pf_volume_listen) and writes the register again.
 */
#include <stdbool.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "pf_board.h"

#define VOL_DEFAULT 60
#define MAX_LISTEN  4

static volatile int s_level = VOL_DEFAULT;
static volatile int s_last = VOL_DEFAULT;          /* the level to come back to after mute */
static void (*s_listen[MAX_LISTEN])(void);
static esp_timer_handle_t s_save;
static volatile int64_t s_changed_us;

static int clamp(int v)
{
    v = (v + 5) / 10 * 10;
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static void save(void *arg)
{
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "vol", (uint8_t)s_level);
        nvs_set_u8(h, "vol_last", (uint8_t)s_last);
        nvs_commit(h);
        nvs_close(h);
    }
}

void pf_volume_init(void)
{
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("cide", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "vol", &v) == ESP_OK) {
            s_level = clamp(v);
        }
        if (nvs_get_u8(h, "vol_last", &v) == ESP_OK && v) {
            s_last = clamp(v) ? clamp(v) : VOL_DEFAULT;
        }
        nvs_close(h);
    }
    const esp_timer_create_args_t a = {.callback = save, .name = "vol_save"};
    esp_timer_create(&a, &s_save);
}

int pf_volume_get(void)
{
    return s_level;
}

void pf_volume_listen(void (*fn)(void))
{
    for (int i = 0; i < MAX_LISTEN; i++) {
        if (!s_listen[i] || s_listen[i] == fn) {
            s_listen[i] = fn;
            return;
        }
    }
}

void pf_volume_set(int pct)
{
    int v = clamp(pct);
    if (v) {
        s_last = v;
    }
    if (v == s_level) {
        return;
    }
    s_level = v;
    s_changed_us = esp_timer_get_time();
    for (int i = 0; i < MAX_LISTEN; i++) {
        if (s_listen[i]) {
            s_listen[i]();
        }
    }
    if (s_save) {
        esp_timer_stop(s_save);
        esp_timer_start_once(s_save, 1500 * 1000);
    }
}

void pf_volume_step(int dir)
{
    pf_volume_set(s_level + (dir > 0 ? 10 : -10));
}

void pf_volume_mute(bool on)
{
    pf_volume_set(on ? 0 : s_last);
}

int64_t pf_volume_changed_us(void)
{
    return s_changed_us;
}

uint8_t pf_volume_reg(int scale_pct, bool alarm)
{
    int level = s_level ? s_level : alarm ? s_last : 0;
    scale_pct = scale_pct < 0 ? 0 : scale_pct > 100 ? 100 : scale_pct;
    int eff = level * scale_pct / 100;
    if (eff <= 0) {
        return 0;                                  /* -95.5 dB: silent */
    }
    return (uint8_t)(0xBF - (100 - eff) * 90 / 100);
}
