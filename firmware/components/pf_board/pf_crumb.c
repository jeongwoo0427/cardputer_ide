#include <string.h>
#include "esp_attr.h"
#include "pf_crumb.h"

#define CRUMB_MAGIC 0xC0FFEE42u

RTC_NOINIT_ATTR static uint32_t s_magic;
RTC_NOINIT_ATTR static char s_where[32];

void pf_crumb_set(const char *where)
{
    strlcpy(s_where, where, sizeof(s_where));
    s_magic = CRUMB_MAGIC;
}

void pf_crumb_clear(void)
{
    s_magic = 0;
}

const char *pf_reset_reason_str(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_PANIC:    return "PANIC (crash)";
    case ESP_RST_INT_WDT:  return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout (power)";
    case ESP_RST_DEEPSLEEP:return "deep sleep wake";
    case ESP_RST_USB:      return "USB reset";
    default:               return "other";
    }
}

void pf_crumb_boot(pf_crumb_report_t *out)
{
    memset(out, 0, sizeof(*out));
    out->reason = esp_reset_reason();
    out->crashed = out->reason == ESP_RST_PANIC || out->reason == ESP_RST_INT_WDT ||
                   out->reason == ESP_RST_TASK_WDT || out->reason == ESP_RST_WDT ||
                   out->reason == ESP_RST_BROWNOUT;
    if (s_magic == CRUMB_MAGIC) {
        memcpy(out->where, s_where, sizeof(out->where));
        out->where[sizeof(out->where) - 1] = '\0';
    }
    s_magic = 0;
}
