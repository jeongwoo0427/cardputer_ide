/*
 * Battery level (ADC1 on GPIO10, 1:2 divider on the Cardputer ADV) and USB
 * power detection. Readings are averaged and cached for 2 s.
 */
#include <stdbool.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "board_pins.h"
#include "pf_board.h"

static const char *TAG = "pf_power";

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static adc_channel_t s_ch;
static SemaphoreHandle_t s_mu;
static pf_battery_t s_last;
static int64_t s_last_us;
static int s_ema = -1;          /* smoothed mV */
static int s_shown = -1;        /* percent last reported */
static bool s_was_usb;
static int s_samples;           /* readings since the average (re)started */
static int s_trend_mv = -1;     /* average at the start of the trend window (charger guess) */
static int64_t s_trend_at;
static bool s_rising;
static int s_fast = -1;         /* quick average (a few readings) for step detection */
static int s_step;              /* readings in a row with the quick average far from the slow one */
/* the charger guess survives a soft reboot (OTA, reset) while the charger stays in */
static RTC_NOINIT_ATTR uint32_t s_rtc_chg;
#define RTC_CHG_ON 0x43484731u  /* "CHG1" */
static bool (*s_usb_fn)(void);

void pf_board_set_usb_probe(bool (*fn)(void)) { s_usb_fn = fn; }

static bool init_adc(void)
{
    if (s_adc) {
        return true;
    }
    adc_unit_t unit;
    if (adc_oneshot_io_to_channel(BOARD_BAT_ADC, &unit, &s_ch) != ESP_OK) {
        return false;
    }
    adc_oneshot_unit_init_cfg_t ucfg = {.unit_id = unit, .ulp_mode = ADC_ULP_MODE_DISABLE};
    if (adc_oneshot_new_unit(&ucfg, &s_adc) != ESP_OK) {
        s_adc = NULL;
        return false;
    }
    adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    adc_oneshot_config_channel(s_adc, s_ch, &ccfg);
    adc_cali_curve_fitting_config_t cc = {.unit_id = unit, .chan = s_ch, .atten = ADC_ATTEN_DB_12,
                                          .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_cali_create_scheme_curve_fitting(&cc, &s_cali) != ESP_OK) {
        s_cali = NULL;
        ESP_LOGW(TAG, "no ADC calibration, battery level is approximate");
    }
    return true;
}

/* Li-ion open-circuit voltage -> percent (piecewise linear) */
static int mv_to_pct(int mv)
{
    static const int tab[][2] = {{4150, 100}, {4050, 90}, {3970, 80}, {3900, 70}, {3840, 60}, {3790, 50},
                                 {3750, 40}, {3710, 30}, {3670, 20}, {3600, 10}, {3450, 3}, {3300, 0}};
    if (mv >= tab[0][0]) {
        return 100;
    }
    for (int i = 1; i < (int)(sizeof(tab) / sizeof(tab[0])); i++) {
        if (mv >= tab[i][0]) {
            return tab[i][1] + (mv - tab[i][0]) * (tab[i - 1][1] - tab[i][1]) / (tab[i - 1][0] - tab[i][0]);
        }
    }
    return 0;
}

void pf_board_battery(pf_battery_t *out)
{
    static bool s_restored;
    if (!s_mu) {
        s_mu = xSemaphoreCreateMutex();
    }
    if (!s_restored) {
        s_restored = true;
        esp_reset_reason_t why = esp_reset_reason();
        s_rising = s_rtc_chg == RTC_CHG_ON && why != ESP_RST_POWERON && why != ESP_RST_BROWNOUT;
        if (!s_rising) {
            s_rtc_chg = 0;
        }
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    int64_t now = esp_timer_get_time();
    if (s_last_us && now - s_last_us < 2000000) {
        *out = s_last;
        xSemaphoreGive(s_mu);
        return;
    }
    pf_battery_t b = {0};
    b.usb = s_usb_fn ? s_usb_fn() : false;
    if (init_adc()) {
        /* an app may have read this channel at another attenuation */
        adc_oneshot_chan_cfg_t ccfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        adc_oneshot_config_channel(s_adc, s_ch, &ccfg);
        int sum = 0, n = 0;
        for (int i = 0; i < 8; i++) {
            int raw, mv;
            if (adc_oneshot_read(s_adc, s_ch, &raw) != ESP_OK) {
                continue;
            }
            if (!s_cali || adc_cali_raw_to_voltage(s_cali, raw, &mv) != ESP_OK) {
                mv = raw * 3100 / 4095;
            }
            sum += mv;
            n++;
        }
        if (n) {
            /*
             * The level is only a voltage reading (the board cannot measure current or see
             * the charger), and the voltage sags with Wi-Fi bursts and the backlight and rises
             * on USB. So: a slow average (about 30 s at one reading per 2 s), and the percent
             * only moves when it is 3 points away from what is shown. A plain charger can't
             * be seen either (no USB data), so a steady rise of the average counts as charging.
             */
            int mv = sum / n * 2;                           /* 1:2 divider */
            /* plugging a charger in lifts the cell voltage at once (pulling it drops it).
             * A quick average that stays 35 mV away from the slow one for 4 readings (~8 s)
             * is a step; a single Wi-Fi burst or backlight change is not. */
            s_fast = s_fast < 0 ? mv : s_fast + (mv - s_fast) / 2;
            int step = s_samples > 15 ? s_fast - s_ema : 0;
            s_step = (step >= 35 || step <= -35) ? s_step + 1 : 0;
            if (s_step >= 4) {
                bool up = step > 0;
                if (up != s_rising) {
                    ESP_LOGI(TAG, "charger %s (step %+d mV)", up ? "in" : "out", step);
                }
                s_rising = up;
                s_rtc_chg = up ? RTC_CHG_ON : 0;
                s_ema = s_fast;                              /* jump the average to the new level */
                s_trend_mv = -1;                             /* restart the trend window */
                s_step = 0;
            }
            if (s_ema < 0 || b.usb != s_was_usb) {
                s_ema = mv;
                s_fast = mv;
                s_shown = -1;
                s_samples = 0;
            } else {
                s_ema += (mv - s_ema) / (s_samples < 8 ? 4 : 16);   /* settle fast, then slow */
            }
            s_samples++;
            s_was_usb = b.usb;
            b.mv = s_ema;
            b.present = b.mv > 2500;
            int pct = mv_to_pct(b.mv);
            if (s_shown >= 0 && s_samples > 15 && abs(pct - s_shown) < 3 && pct != 100 && pct != 0) {
                pct = s_shown;                                  /* hysteresis: ignore small wobble */
            }
            s_shown = pct;
            b.pct = pct;
            if (s_samples > 30 && (s_trend_mv < 0 || now - s_trend_at >= 300000000LL)) {
                /* constant-current charging lifts the cell only a few mV a minute;
                 * the window starts once the average has settled (~1 min after boot) */
                if (s_trend_mv > 0) {
                    int d = s_ema - s_trend_mv;
                    bool was = s_rising;
                    if (d >= 6) {                                   /* +6 mV in 5 min */
                        s_rising = true;
                    } else if (d <= -5) {                           /* falling: on battery */
                        s_rising = false;
                    }                                               /* flat: keep (near full) */
                    ESP_LOGI(TAG, "battery trend %+d mV / 5 min%s", d,
                             was != s_rising ? (s_rising ? ", charging" : ", not charging") : "");
                }
                s_rtc_chg = s_rising ? RTC_CHG_ON : 0;
                s_trend_mv = s_ema;
                s_trend_at = now;
            }
            /* a guess either way: the board has no charge-status pin */
            b.charging = b.present && pct < 100 && (b.usb || s_rising);
        }
    }
    s_last = b;
    s_last_us = now;
    *out = b;
    xSemaphoreGive(s_mu);
}

/* ---- apps: ADC1 raw reads with their own attenuation (pf_appapi) ---- */

static const adc_atten_t ATTENS[4] = {ADC_ATTEN_DB_0, ADC_ATTEN_DB_2_5, ADC_ATTEN_DB_6, ADC_ATTEN_DB_12};

static int atten_index(int atten)
{
    for (int i = 0; i < 4; i++) {
        if ((int)ATTENS[i] == atten) {
            return i;
        }
    }
    return -1;
}

esp_err_t pf_board_adc_raw(int ch, int atten, int *raw)
{
    if (ch < 0 || ch > 9 || atten_index(atten) < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_mu) {
        s_mu = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    esp_err_t err = ESP_FAIL;
    if (init_adc()) {
        adc_oneshot_chan_cfg_t cc = {.atten = (adc_atten_t)atten, .bitwidth = ADC_BITWIDTH_DEFAULT};
        err = adc_oneshot_config_channel(s_adc, (adc_channel_t)ch, &cc);
        if (err == ESP_OK) {
            err = adc_oneshot_read(s_adc, (adc_channel_t)ch, raw);
        }
    }
    xSemaphoreGive(s_mu);
    return err;
}

esp_err_t pf_board_adc_cal(int ch, int atten, int raw, int *mv)
{
    static adc_cali_handle_t cal[10][4];
    static bool tried[10][4];
    int a = atten_index(atten);
    if (ch < 0 || ch > 9 || a < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!tried[ch][a]) {
        tried[ch][a] = true;
        adc_cali_curve_fitting_config_t cf = {.unit_id = ADC_UNIT_1, .chan = (adc_channel_t)ch,
                                              .atten = (adc_atten_t)atten, .bitwidth = ADC_BITWIDTH_DEFAULT};
        if (adc_cali_create_scheme_curve_fitting(&cf, &cal[ch][a]) != ESP_OK) {
            cal[ch][a] = NULL;
        }
    }
    if (!cal[ch][a]) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    return adc_cali_raw_to_voltage(cal[ch][a], raw, mv);
}

/* ---- other ADC1 pins (Grove G1 = ADC1_CH0, G2 = ADC1_CH1) on the same unit ---- */

esp_err_t pf_board_adc_mv(int gpio, int *mv)
{
    if (!s_mu) {
        s_mu = xSemaphoreCreateMutex();
    }
    adc_unit_t unit;
    adc_channel_t ch;
    if (adc_oneshot_io_to_channel(gpio, &unit, &ch) != ESP_OK || unit != ADC_UNIT_1) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (!init_adc()) {
        xSemaphoreGive(s_mu);
        return ESP_FAIL;
    }
    adc_oneshot_chan_cfg_t cc = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    adc_oneshot_config_channel(s_adc, ch, &cc);
    static adc_cali_handle_t cal[10];          /* one per ADC1 channel, made on first use */
    static bool cal_tried[10];
    adc_cali_handle_t c = NULL;
    if (ch >= 0 && ch < 10) {
        if (!cal_tried[ch]) {
            cal_tried[ch] = true;
            adc_cali_curve_fitting_config_t cf = {.unit_id = ADC_UNIT_1, .chan = ch, .atten = ADC_ATTEN_DB_12,
                                                  .bitwidth = ADC_BITWIDTH_DEFAULT};
            if (adc_cali_create_scheme_curve_fitting(&cf, &cal[ch]) != ESP_OK) {
                cal[ch] = NULL;
            }
        }
        c = cal[ch];
    }
    int sum = 0, n = 0;
    for (int i = 0; i < 16; i++) {
        int raw, v;
        if (adc_oneshot_read(s_adc, ch, &raw) != ESP_OK) {
            continue;
        }
        if (!c || adc_cali_raw_to_voltage(c, raw, &v) != ESP_OK) {
            v = raw * 3100 / 4095;
        }
        sum += v;
        n++;
    }
    xSemaphoreGive(s_mu);
    if (!n) {
        return ESP_FAIL;
    }
    *mv = sum / n;
    return ESP_OK;
}
