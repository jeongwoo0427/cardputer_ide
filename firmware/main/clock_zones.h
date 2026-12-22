/* Cities for the world clock: standard offset and daylight-saving rule (clock_zones.c). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

typedef struct {
    const char *name;
    int16_t std_min;            /* minutes east of UTC, standard time */
    uint8_t dst;                /* DST_* */
} clock_city_t;

enum { DST_NONE, DST_US, DST_EU, DST_AU, DST_NZ };

extern const clock_city_t CLOCK_CITIES[];
extern const int CLOCK_NCITIES;

/** Minutes east of UTC in that city at that moment (daylight saving included). */
int clock_city_offset(const clock_city_t *c, time_t utc);
