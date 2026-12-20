#pragma once
#include <stdint.h>

/** Microseconds since boot (64-bit: it does not wrap around). */
int64_t esp_timer_get_time(void);
