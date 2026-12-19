#include <stdarg.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_log.h"
#include "pf_log.h"

#define RING_SIZE (16 * 1024)

static char s_ring[RING_SIZE];
static uint32_t s_total;                 /* bytes written since boot */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static FILE *s_console;   /* the real console stream (never the tee) */

void pf_log_write(const char *data, size_t len)
{
    portENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < len; i++) {
        s_ring[(s_total + i) % RING_SIZE] = data[i];
    }
    s_total += len;
    portEXIT_CRITICAL(&s_mux);
}

size_t pf_log_read(uint32_t since, char *out, size_t max, uint32_t *next)
{
    portENTER_CRITICAL(&s_mux);
    uint32_t total = s_total;
    uint32_t oldest = total > RING_SIZE ? total - RING_SIZE : 0;
    if (since < oldest || since > total) {
        since = oldest;
    }
    size_t n = total - since;
    if (n > max) {
        n = max;
    }
    for (size_t i = 0; i < n; i++) {
        out[i] = s_ring[(since + i) % RING_SIZE];
    }
    portEXIT_CRITICAL(&s_mux);
    *next = since + n;
    return n;
}

uint32_t pf_log_end(void)
{
    portENTER_CRITICAL(&s_mux);
    uint32_t t = s_total;
    portEXIT_CRITICAL(&s_mux);
    return t;
}

/* ESP_LOGx from any task lands here. */
static int log_hook(const char *fmt, va_list ap)
{
    char buf[256];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(buf, sizeof(buf), fmt, copy);
    va_end(copy);
    if (n > 0) {
        pf_log_write(buf, n < (int)sizeof(buf) ? (size_t)n : sizeof(buf) - 1);
    }
    /* Write to the real console, not to `stdout`: in the app runner task
     * stdout is the tee, which would copy this line into the ring twice. */
    return vfprintf(s_console, fmt, ap);
}

void pf_log_init(void)
{
    s_console = stdout;   /* call from a task whose stdout is the console */
    esp_log_set_vprintf(log_hook);
}

/* ---- per-task stdout tee ---- */

static int tee_write(void *cookie, const char *buf, int n)
{
    FILE *console = cookie;
    pf_log_write(buf, (size_t)n);
    fwrite(buf, 1, (size_t)n, console);
    fflush(console);
    return n;
}

FILE *pf_log_tee_open(FILE *console)
{
    FILE *f = funopen(console, NULL, tee_write, NULL, NULL);
    if (f) {
        setvbuf(f, NULL, _IOLBF, 256);
    }
    return f;
}
