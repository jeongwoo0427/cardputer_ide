/*
 * Time zone: an offset from UTC chosen in Settings, kept in NVS (cide / tz_min) and
 * applied as the TZ variable. The clock itself comes from the internet (SNTP, started by
 * pf_net when Wi-Fi gets an address); until then time() is 1970.
 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "nvs.h"
#include "ui_priv.h"

/* minutes east of UTC */
static const int16_t ZONES[] = {-720, -660, -600, -570, -540, -480, -420, -360, -300, -240, -210, -180, -120, -60,
                                0, 60, 120, 180, 210, 240, 270, 300, 330, 345, 360, 390, 420, 480, 525, 540, 570,
                                600, 630, 660, 720, 765, 780, 840};
#define NZ ((int)(sizeof(ZONES) / sizeof(ZONES[0])))

static int s_min;

static void apply(void)
{
    /* POSIX TZ has the sign the other way round: UTC+9 is "UTC-9" */
    char tz[24];
    int a = abs(s_min);
    snprintf(tz, sizeof(tz), "UTC%c%d:%02d", s_min > 0 ? '-' : '+', a / 60, a % 60);
    setenv("TZ", tz, 1);
    tzset();
}

void ui_time_init(void)
{
    nvs_handle_t h;
    int16_t v = 0;
    if (nvs_open("cide", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i16(h, "tz_min", &v);
        nvs_close(h);
    }
    s_min = v;
    apply();
}

int ui_tz_min(void)
{
    return s_min;
}

void ui_tz_name(char *out, size_t n)
{
    int a = abs(s_min);
    if (a % 60) {
        snprintf(out, n, "UTC%c%d:%02d", s_min < 0 ? '-' : '+', a / 60, a % 60);
    } else {
        snprintf(out, n, "UTC%c%d", s_min < 0 ? '-' : '+', a / 60);
    }
}

void ui_tz_step(int dir)
{
    int i = 0;
    while (i < NZ && ZONES[i] != s_min) {
        i++;
    }
    if (i == NZ) {
        i = 14;                              /* UTC */
    }
    s_min = ZONES[ui_wrap(i, dir, NZ)];
    nvs_handle_t h;
    if (nvs_open("cide", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i16(h, "tz_min", (int16_t)s_min);
        nvs_commit(h);
        nvs_close(h);
    }
    apply();
}
