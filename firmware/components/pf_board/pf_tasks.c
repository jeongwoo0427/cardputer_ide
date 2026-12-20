/* Per-task stack use: the least free stack each task ever had (high-water mark).
 * Needs CONFIG_FREERTOS_USE_TRACE_FACILITY. Shown in Settings > System monitor and
 * GET /tasks, so stack sizes can be cut from measured numbers. */
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pf_board.h"

static int by_free(const void *a, const void *b)
{
    const pf_task_stat_t *x = a, *y = b;
    return x->stack_free < y->stack_free ? -1 : x->stack_free > y->stack_free;
}

int pf_board_task_stats(pf_task_stat_t *out, int max)
{
#if CONFIG_FREERTOS_USE_TRACE_FACILITY
    UBaseType_t n = uxTaskGetNumberOfTasks() + 2;
    TaskStatus_t *st = malloc(n * sizeof(TaskStatus_t));
    if (!st) {
        return 0;
    }
    n = uxTaskGetSystemState(st, n, NULL);
    int cnt = 0;
    for (UBaseType_t i = 0; i < n && cnt < max; i++, cnt++) {
        strlcpy(out[cnt].name, st[i].pcTaskName, sizeof(out[cnt].name));
        out[cnt].stack_free = st[i].usStackHighWaterMark;   /* ESP-IDF: in bytes */
        out[cnt].prio = (uint8_t)st[i].uxCurrentPriority;
        out[cnt].core = -1;                                   /* core id needs FREERTOS_VTASKLIST_INCLUDE_COREID */
    }
    free(st);
    qsort(out, cnt, sizeof(*out), by_free);
    return cnt;
#else
    (void)out; (void)max;
    return 0;
#endif
}
