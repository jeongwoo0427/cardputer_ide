#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "pf_crumb.h"

typedef struct {
    bool              i2c_ok;
    bool              sd_ok;
    uint32_t          sd_mb;
    bool              kbd_ok;
    pf_crumb_report_t crash;
} ui_ctx_t;

/** Run the on-device menu (Home / Apps / WebIDE / Wi-Fi / Settings / About). Never returns. */
void ui_run(const ui_ctx_t *ctx);
