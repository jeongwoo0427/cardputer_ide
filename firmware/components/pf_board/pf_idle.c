/*
 * Backlight (PWM on GPIO38) and idle handling:
 *   no key for t_dim  -> backlight at dim level
 *   no key for t_off  -> backlight off (the picture is kept; a key turns it back on)
 *   no key for t_sleep-> deep sleep; only G0 wakes it (it boots again)
 * G0 on the home screen: short press = screen off until G0 again, hold = deep sleep.
 * 0 = never. Settings live in NVS "cide" (bl, bl_dim, t_dim, t_off, t_sleep).
 * Activity: key presses, and actions from the web IDE (save, build, run, upload, settings).
 * The same rules on battery and on USB (defaults: dim 1 min, screen off 10 min, sleep 1 h).
 * Deep sleep waits while WebIDE mode runs on the Cardputer (pf_power_hold); its timer
 * then starts from when that ended.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "nvs.h"
#include "board_pins.h"
#include "pf_board.h"

static const char *TAG = "pf_idle";
#define NVS_NS "cide"

static pf_power_cfg_t s_cfg = {.bright = 70, .dim_bright = 25, .t_dim = 60, .t_off = 600, .t_sleep = 3600};
static volatile int64_t s_last_us;
static volatile int s_state = -1;          /* 0 on, 1 dim, 2 off */
static volatile bool s_keep_on;     /* an app draws: no dim / off */
static volatile int s_app_pct = -1; /* an app's brightness, -1 = the user's */
static volatile int64_t s_sleep_req;       /* "sleep now" asked at this time */
static volatile int s_hold;                /* no deep sleep while > 0 (WebIDE, a Clock timer...) */
static volatile bool s_forced_off;         /* screen off by hand (G0 on home) until a key */
static int64_t s_hold_last;                /* last time something held sleep off */
static void (*s_pre_sleep)(void);
static bool s_ledc;

static void ledc_attach(void)
{
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_1,
        .freq_hz = 256,             /* the backlight driver stays dark at kHz PWM (M5GFX uses 256 Hz too) */
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&t);
    ledc_channel_config_t c = {
        .gpio_num = BOARD_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_1,
        .timer_sel = LEDC_TIMER_1,
        .duty = 0,
    };
    s_ledc = ledc_channel_config(&c) == ESP_OK;
}

/*
 * percent -> duty with a rough gamma so steps look even. The panel goes dark below
 * about 28 % of the old linear scale, so 0 % here starts at 20 % of it: every step
 * of the slider is visible. on = false turns the backlight fully off.
 */
static void set_level(int pct, bool on)
{
    if (!s_ledc) {
        return;
    }
    pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    int lvl = 20 + pct * 80 / 100;
    uint32_t duty = on ? (uint32_t)(lvl * lvl * 1023 / 10000) : 0;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

static void (*s_state_cb)(int);
void pf_power_set_state_cb(void (*fn)(int)) { s_state_cb = fn; }

static void apply_state(int st)
{
    bool changed = st != s_state;
    s_state = st;
    if (changed && s_state_cb) {
        s_state_cb(st);
    }
    if (s_app_pct >= 0 && st == 0) {
        set_level(s_app_pct, s_app_pct > 0);
        return;
    }
    set_level(st == 0 ? s_cfg.bright : s_cfg.dim_bright, st <= 1);
}

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t u8;
    uint16_t u16;
    /* "bl2"/"bl_dim2": brightness on the 0.9.28 scale (older "bl"/"bl_dim" are ignored) */
    if (nvs_get_u8(h, "bl2", &u8) == ESP_OK) s_cfg.bright = u8;
    if (nvs_get_u8(h, "bl_dim2", &u8) == ESP_OK) s_cfg.dim_bright = u8;
    if (nvs_get_u16(h, "t_dim", &u16) == ESP_OK) s_cfg.t_dim = u16;
    if (nvs_get_u16(h, "t_off", &u16) == ESP_OK) s_cfg.t_off = u16;
    if (nvs_get_u16(h, "t_sleep", &u16) == ESP_OK) s_cfg.t_sleep = u16;
    nvs_close(h);
}

static void enter_sleep(void)
{
    ESP_LOGW(TAG, "deep sleep (G0 wakes)");
    if (s_pre_sleep) {
        s_pre_sleep();              /* keyboard FIFO cleared, Wi-Fi off, LCD off */
    }
    set_level(0, false);
    ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
    gpio_set_level(BOARD_LCD_BL, 0);
    gpio_hold_en(BOARD_LCD_BL);
    gpio_deep_sleep_hold_en();
    const uint64_t mask = 1ULL << BOARD_BTN_G0;   /* only G0: keys in a bag must not wake it */
    rtc_gpio_pullup_en(BOARD_BTN_G0);
    rtc_gpio_pulldown_dis(BOARD_BTN_G0);
    rtc_gpio_pullup_en(BOARD_KBD_INT);
    rtc_gpio_pulldown_dis(BOARD_KBD_INT);
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);   /* keep the pull-ups */
    esp_sleep_enable_ext1_wakeup_io(mask, ESP_EXT1_WAKEUP_ANY_LOW);
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_deep_sleep_start();
}


/* other components' watchers share this task (pf_board_add_poll) */
#define MAX_POLLS 4
static struct { void (*fn)(void); int every, left; } s_polls[MAX_POLLS];
static int s_npolls;

void pf_board_add_poll(void (*fn)(void), int period_ms)
{
    if (s_npolls < MAX_POLLS && fn) {
        int every = period_ms / 250 > 0 ? period_ms / 250 : 1;
        s_polls[s_npolls].every = every;
        s_polls[s_npolls].left = every;
        s_polls[s_npolls].fn = fn;          /* set last: the task reads fn */
        s_npolls++;
    }
}

static void idle_task(void *arg)
{
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(250));
        for (int i = 0; i < s_npolls; i++) {
            if (s_polls[i].fn && --s_polls[i].left <= 0) {
                s_polls[i].left = s_polls[i].every;
                s_polls[i].fn();
            }
        }
        int64_t now = esp_timer_get_time();
        if (s_keep_on) {
            s_last_us = now;
        }
        if (s_sleep_req && now - s_sleep_req > 600000) {
            enter_sleep();
        }
        int64_t idle_s = (now - s_last_us) / 1000000;
        if (s_cfg.t_sleep) {
            if (s_hold) {
                s_hold_last = now;
            }
            int64_t since = s_last_us > s_hold_last ? s_last_us : s_hold_last;
            if ((now - since) / 1000000 >= s_cfg.t_sleep) {
                enter_sleep();
            }
        }
        int want = s_forced_off ? 2 : (s_cfg.t_off && idle_s >= s_cfg.t_off) ? 2 : (s_cfg.t_dim && idle_s >= s_cfg.t_dim) ? 1 : 0;
        if (want != s_state) {
            apply_state(want);
        }
    }
}

void pf_power_start(void)
{
    gpio_hold_dis(BOARD_LCD_BL);
    esp_log_level_set("ledc", ESP_LOG_ERROR);   /* "GPIO 38 is not usable" on every re-attach */
    load();
    ledc_attach();
    s_last_us = esp_timer_get_time();
    apply_state(0);
    xTaskCreate(idle_task, "pf_idle", 3584, NULL, 2, NULL);   /* + the USB watcher (pf_board_add_poll) */
    esp_sleep_wakeup_cause_t c = esp_sleep_get_wakeup_cause();
    ESP_LOGI(TAG, "backlight %d%%, dim %ds, off %ds, sleep %ds%s", s_cfg.bright, s_cfg.t_dim, s_cfg.t_off,
             s_cfg.t_sleep, c == ESP_SLEEP_WAKEUP_EXT1 ? " (woke from sleep)" : "");
}

bool pf_power_locked(void) { return s_forced_off; }

bool pf_power_activity(void)
{
    s_forced_off = false;
    bool was_off = s_state == 2;
    s_last_us = esp_timer_get_time();
    if (s_state != 0) {
        apply_state(0);
    }
    return was_off;
}

void pf_power_wake(void)
{
    s_last_us = esp_timer_get_time();
    if (!s_ledc) {
        return;
    }
    ledc_attach();                  /* an app may have taken GPIO38 as a plain output */
    apply_state(0);
}

void pf_power_get(pf_power_cfg_t *out)
{
    *out = s_cfg;
}

static uint8_t clamp_pct(int v, int lo) { return v < lo ? lo : v > 100 ? 100 : v; }

void pf_power_set(const pf_power_cfg_t *c)
{
    s_cfg.bright = clamp_pct(c->bright, 5);
    s_cfg.dim_bright = clamp_pct(c->dim_bright, 0);
    s_cfg.t_dim = c->t_dim;
    s_cfg.t_off = c->t_off;
    s_cfg.t_sleep = c->t_sleep;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "bl2", s_cfg.bright);
        nvs_set_u8(h, "bl_dim2", s_cfg.dim_bright);
        nvs_erase_key(h, "bl");
        nvs_erase_key(h, "bl_dim");
        nvs_set_u16(h, "t_dim", s_cfg.t_dim);
        nvs_set_u16(h, "t_off", s_cfg.t_off);
        nvs_set_u16(h, "t_sleep", s_cfg.t_sleep);
        nvs_commit(h);
        nvs_close(h);
    }
    s_last_us = esp_timer_get_time();
    apply_state(0);                 /* show the new brightness right away */
}

int pf_power_bright_step(int dir)
{
    pf_power_cfg_t c = s_cfg;
    int v = (c.bright + 5) / 10 * 10 + (dir > 0 ? 10 : -10);
    c.bright = (uint8_t)(v < 10 ? 10 : v > 100 ? 100 : v);
    pf_power_set(&c);
    return s_cfg.bright;
}

void pf_power_preview(int pct)
{
    s_last_us = esp_timer_get_time();
    s_state = 0;
    set_level(pct, true);
}

int pf_power_state(void) { return s_state; }

void pf_power_hold(bool on)
{
    s_hold = on ? s_hold + 1 : s_hold > 0 ? s_hold - 1 : 0;   /* each hold(true) pairs with a hold(false) */
    s_hold_last = esp_timer_get_time();
}

int64_t pf_power_last_activity_us(void) { return s_last_us; }

void pf_power_keep_on(bool on)
{
    s_keep_on = on;
    s_last_us = esp_timer_get_time();
    if (on && s_state != 0) {
        apply_state(0);
    }
}

void pf_power_app_brightness(int pct)
{
    s_app_pct = pct < 0 ? -1 : pct > 100 ? 100 : pct;
    s_last_us = esp_timer_get_time();
    if (s_ledc) {
        apply_state(0);
    }
}

void pf_power_set_pre_sleep(void (*fn)(void)) { s_pre_sleep = fn; }

void pf_power_sleep_now(void) { s_sleep_req = esp_timer_get_time(); }

void pf_power_screen_off(void)
{
    s_forced_off = true;
    apply_state(2);
}
