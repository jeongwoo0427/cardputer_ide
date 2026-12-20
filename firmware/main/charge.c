/*
 * Charge mode: what the Cardputer runs instead of deep sleep while a charger is in.
 *
 * Only the LCD, the keyboard and the backlight start (no Wi-Fi, SD or app runtimes),
 * so nearly all of the charger's current goes into the cell. The screen is off; any
 * key shows it for 10 s. G0 boots the firmware normally. When the charger comes out,
 * or the voltage stops rising (not charging after all, or about full), it goes back
 * to deep sleep, which keeps watching for a charger (pf_power_charge_check).
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "pf_board.h"
#include "pf_kbd.h"
#include "pf_ui.h"
#include "charge.h"

static const char *TAG = "charge";

#define BG        PF_RGB(16, 18, 26)
#define FG        PF_RGB(220, 224, 232)
#define DIM       PF_RGB(110, 116, 132)
#define BLUE      PF_RGB(80, 200, 255)
#define GREEN     PF_RGB(110, 220, 130)
#define EDGE      PF_RGB(60, 66, 86)
#define EMPTY     PF_RGB(30, 34, 48)

#define SHOW_S        10        /* a key shows the screen this long */
#define WINDOW_US     (10 * 60 * 1000000LL)
#define RISE_MV       4         /* less than this in a window: not charging */
#define CV_MV         4100      /* above this the charger holds the voltage: flat is normal */

/* battery: 150 x 34 body + nub, filled to pct */
static void draw(const pf_battery_t *b, int64_t since_us, bool full)
{
    const int bx = 40, by = 38, bw = 150, bh = 34;
    uint16_t col = full ? GREEN : BLUE;
    pf_ui_fill(0, 0, PF_UI_W, 30, BG);
    pf_ui_text_center(8, &pf_font_l, col, BG, full ? "Charged" : "Charging");

    pf_ui_fill(bx, by, bw, bh, EDGE);
    pf_ui_fill(bx + 2, by + 2, bw - 4, bh - 4, BG);
    pf_ui_fill(bx + bw, by + 10, 6, bh - 20, EDGE);
    int inner = bw - 8, f = inner * b->pct / 100;
    pf_ui_fill(bx + 4, by + 4, f, bh - 8, col);
    pf_ui_fill(bx + 4 + f, by + 4, inner - f, bh - 8, EMPTY);

    char t[32], u[40];
    snprintf(t, sizeof(t), "%d%%", b->pct);
    pf_ui_fill(0, 78, PF_UI_W, 22, BG);
    pf_ui_text_center(80, &pf_font_l, FG, BG, t);

    int min = (int)((esp_timer_get_time() - since_us) / 60000000LL);
    if (min < 60) {
        snprintf(u, sizeof(u), "%d.%02d V    %d min", b->mv / 1000, b->mv % 1000 / 10, min);
    } else {
        snprintf(u, sizeof(u), "%d.%02d V    %d h %02d min", b->mv / 1000, b->mv % 1000 / 10, min / 60, min % 60);
    }
    pf_ui_fill(0, 104, PF_UI_W, 14, BG);
    pf_ui_text_center(105, &pf_font_s, DIM, BG, u);
    pf_ui_fill(0, 122, PF_UI_W, PF_UI_H - 122, BG);
    pf_ui_text_center(123, &pf_font_s, DIM, BG, "G0  start      any key  show");
}

static void before_sleep(void)
{
    pf_kbd_prepare_sleep();
    pf_ui_display_off();
}

static void to_sleep(const char *why)
{
    ESP_LOGW(TAG, "leaving charge mode: %s", why);
    pf_board_set_charger(false);    /* so going to sleep does not start charge mode again */
    pf_power_sleep_now();
    vTaskDelay(portMAX_DELAY);
}

void charge_mode(void)
{
    ESP_LOGI(TAG, "charge mode");
    if (nvs_flash_init() != ESP_OK) {
        ESP_LOGW(TAG, "no NVS: default brightness");
    }
    pf_ui_init();
    pf_ui_clear(BG);
    if (pf_board_i2c_bus()) {
        pf_kbd_init(pf_board_i2c_bus());
    }
    pf_power_set_pre_sleep(before_sleep);
    pf_power_start();
    pf_power_cfg_t cfg;
    pf_power_get(&cfg);
    cfg.t_dim = 0;
    cfg.t_off = SHOW_S;
    cfg.t_sleep = 0;                /* this loop decides when to sleep */
    pf_power_set_temp(&cfg);
    pf_board_set_charger(true);

    const int64_t t0 = esp_timer_get_time();
    int64_t win_at = 0;
    int win_mv = -1, flat = 0;
    bool g0_was = true;             /* G0 must be let go first */
    pf_battery_t b;
    pf_board_battery(&b);
    draw(&b, t0, false);
    int64_t next_draw = 0;
    int st_was = 0;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(100));
        bool g0 = pf_kbd_g0_down();
        if (g0 && !g0_was) {
            ESP_LOGI(TAG, "G0: normal boot");
            pf_ui_fill(0, 122, PF_UI_W, PF_UI_H - 122, BG);
            pf_ui_text_center(123, &pf_font_s, FG, BG, "Starting...");
            vTaskDelay(pdMS_TO_TICKS(150));
            esp_restart();          /* the charger guess survives this (RTC) */
        }
        g0_was = g0;
        pf_key_t k;
        while (pf_kbd_get(&k, 0)) {
        }                           /* keys only show the screen (done by the keyboard code) */

        int st = pf_power_state();
        if (st != 2 && st_was == 2) {
            next_draw = 0;          /* the screen came back: fresh numbers now */
        }
        st_was = st;
        int64_t now = esp_timer_get_time();
        if (now < next_draw) {
            continue;
        }
        next_draw = now + 2000000;
        pf_board_battery(&b);
        if (!b.present) {
            continue;
        }
        if (!pf_board_charger_in()) {
            to_sleep("charger out");
        }
        /* the board can't see the charger: judge by the voltage over 10 min windows
         * (it starts 1 min in, once the average has settled with the screen off) */
        if (win_mv < 0 && now - t0 > 60000000LL) {
            win_mv = b.mv;
            win_at = now;
        } else if (win_mv >= 0 && now - win_at >= WINDOW_US) {
            int d = b.mv - win_mv;
            ESP_LOGI(TAG, "%+d mV in 10 min at %d mV", d, b.mv);
            if (b.mv < CV_MV && d < RISE_MV) {
                to_sleep("not rising");
            }
            flat = b.mv >= CV_MV && d < RISE_MV ? flat + 1 : 0;
            if (flat >= 2) {        /* held at the top for 20 min: done (the charger
                                     * finishes on its own; sleep draws less) */
                draw(&b, t0, true);
                pf_power_activity();
                vTaskDelay(pdMS_TO_TICKS(5000));
                to_sleep("full");
            }
            win_mv = b.mv;
            win_at = now;
        }
        if (pf_power_state() != 2) {
            draw(&b, t0, false);
        }
    }
}
