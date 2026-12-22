/*
 * World clock cities. Daylight saving follows today's rules:
 *   US  2nd Sunday of March 02:00 local -> 1st Sunday of November 02:00 local
 *   EU  last Sunday of March 01:00 UTC  -> last Sunday of October 01:00 UTC
 *   AU  1st Sunday of October 02:00 local -> 1st Sunday of April 03:00 local (southern)
 *   NZ  last Sunday of September 02:00 local -> 1st Sunday of April 03:00 local
 */
#include "clock_zones.h"

const clock_city_t CLOCK_CITIES[] = {
    {"Honolulu", -600, DST_NONE},     {"Anchorage", -540, DST_US},    {"Los Angeles", -480, DST_US},
    {"San Francisco", -480, DST_US},  {"Vancouver", -420, DST_NONE},   {"Denver", -420, DST_US},
    {"Phoenix", -420, DST_NONE},      {"Chicago", -360, DST_US},      {"Mexico City", -360, DST_NONE},
    {"New York", -300, DST_US},       {"Toronto", -300, DST_US},      {"Sao Paulo", -180, DST_NONE},
    {"Buenos Aires", -180, DST_NONE}, {"Reykjavik", 0, DST_NONE},     {"UTC", 0, DST_NONE},
    {"London", 0, DST_EU},            {"Lisbon", 0, DST_EU},          {"Lagos", 60, DST_NONE},
    {"Paris", 60, DST_EU},            {"Berlin", 60, DST_EU},         {"Madrid", 60, DST_EU},
    {"Rome", 60, DST_EU},             {"Stockholm", 60, DST_EU},      {"Athens", 120, DST_EU},
    {"Kyiv", 120, DST_EU},            {"Johannesburg", 120, DST_NONE}, {"Istanbul", 180, DST_NONE},
    {"Moscow", 180, DST_NONE},        {"Nairobi", 180, DST_NONE},     {"Dubai", 240, DST_NONE},
    {"Karachi", 300, DST_NONE},       {"Delhi", 330, DST_NONE},       {"Kathmandu", 345, DST_NONE},
    {"Dhaka", 360, DST_NONE},         {"Bangkok", 420, DST_NONE},     {"Jakarta", 420, DST_NONE},
    {"Hanoi", 420, DST_NONE},         {"Singapore", 480, DST_NONE},   {"Hong Kong", 480, DST_NONE},
    {"Shanghai", 480, DST_NONE},      {"Taipei", 480, DST_NONE},      {"Manila", 480, DST_NONE},
    {"Perth", 480, DST_NONE},         {"Seoul", 540, DST_NONE},       {"Tokyo", 540, DST_NONE},
    {"Brisbane", 600, DST_NONE},      {"Sydney", 600, DST_AU},        {"Melbourne", 600, DST_AU},
    {"Auckland", 720, DST_NZ},
};
const int CLOCK_NCITIES = sizeof(CLOCK_CITIES) / sizeof(CLOCK_CITIES[0]);

/* days since 1970-01-01 of a date (proleptic Gregorian) */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* day of the month of the n-th Sunday (n = -1: the last) */
static int sunday(int y, int m, int n)
{
    if (n > 0) {
        int64_t d1 = days_from_civil(y, m, 1);
        int wd = (int)((d1 + 4) % 7);               /* 1970-01-01 was a Thursday; 0 = Sunday */
        int first = 1 + (7 - wd) % 7;
        return first + 7 * (n - 1);
    }
    static const int ml[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int last = ml[m - 1] + (m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0));
    int64_t dl = days_from_civil(y, m, last);
    int wd = (int)((dl + 4) % 7);
    return last - wd;
}

/* UTC seconds of a local wall-clock time, at offset off_min */
static int64_t at(int y, int m, int d, int hour, int off_min)
{
    return days_from_civil(y, m, d) * 86400 + hour * 3600 - off_min * 60;
}

int clock_city_offset(const clock_city_t *c, time_t utc)
{
    int std = c->std_min;
    if (c->dst == DST_NONE) {
        return std;
    }
    /* the year in that city (standard time is close enough for the boundaries) */
    int64_t t = (int64_t)utc;
    int64_t days = (t + std * 60) / 86400 - ((t + std * 60) % 86400 < 0);
    /* civil from days */
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int y = (int)(yoe + era * 400);
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    y += m <= 2;
    bool on = false;
    switch (c->dst) {
    case DST_US:
        on = t >= at(y, 3, sunday(y, 3, 2), 2, std) && t < at(y, 11, sunday(y, 11, 1), 2, std + 60);
        break;
    case DST_EU:
        on = t >= at(y, 3, sunday(y, 3, -1), 1, 0) && t < at(y, 10, sunday(y, 10, -1), 1, 0);
        break;
    case DST_AU:        /* southern: on from October to April of the next year */
        on = t >= at(y, 10, sunday(y, 10, 1), 2, std) || t < at(y, 4, sunday(y, 4, 1), 3, std + 60);
        break;
    case DST_NZ:
        on = t >= at(y, 9, sunday(y, 9, -1), 2, std) || t < at(y, 4, sunday(y, 4, 1), 3, std + 60);
        break;
    }
    return on ? std + 60 : std;
}
