#pragma once

#include <stdbool.h>
#include "esp_system.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Crash breadcrumbs: a short "where am I" string kept in RTC memory, which
 * survives a panic or watchdog reset (not a power cycle). Set it before risky
 * steps; after a crash the next boot can say where it died.
 */
void pf_crumb_set(const char *where);
void pf_crumb_clear(void);

typedef struct {
    bool               crashed;     /* last reset was panic / watchdog / brownout */
    esp_reset_reason_t reason;
    char               where[32];   /* last breadcrumb before that reset ("" if none) */
} pf_crumb_report_t;

/** Call once at boot, before any pf_crumb_set(). */
void pf_crumb_boot(pf_crumb_report_t *out);

const char *pf_reset_reason_str(esp_reset_reason_t r);

#ifdef __cplusplus
}
#endif
