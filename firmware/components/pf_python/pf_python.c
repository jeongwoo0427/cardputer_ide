/*
 * Python apps: MicroPython (embed port) running a source file from the SD
 * card in the app runner task. Each run gets a fresh interpreter and its
 * own GC heap, freed afterwards, so nothing is held while no app runs.
 *
 * Errors print a normal traceback ("File "main.py", line N") to the log,
 * which the web IDE uses to mark the line. Stop = KeyboardInterrupt.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "xtensa/hal.h"
#include "pf_crumb.h"
#include "pf_python.h"

#include "py/compile.h"
#include "py/gc.h"
#include "py/lexer.h"
#include "py/mperrno.h"
#include "py/nlr.h"
#include "py/runtime.h"
#include "py/stackctrl.h"

static const char *TAG = "pf_python";

#define SRC_MAX        (64 * 1024)
#define STACK_LIMIT    (10 * 1024)     /* runner stack is 16 KB; keep a margin for C calls */
#define STOP_MSG       "stopped by user"

static volatile bool s_running;
static volatile bool s_stop;
static int64_t s_last_yield;

static size_t free_internal(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

/* ---- MicroPython port hooks ---- */

void gc_collect(void)
{
    /* Xtensa keeps live values in register windows: spill them to the stack
     * so the GC sees every reference (same as MicroPython's esp32 port). */
    gc_collect_start();
    xthal_window_spill();
    volatile uint32_t sp = (uint32_t)esp_cpu_get_sp();
    gc_collect_root((void **)sp, ((uint32_t)MP_STATE_THREAD(stack_top) - sp) / sizeof(uint32_t));
    gc_collect_end();
}

void nlr_jump_fail(void *val)
{
    ESP_LOGE(TAG, "uncaught NLR jump %p", val);
    abort();
}

/* Called every ~1000 bytecodes: a tight Python loop must still let the idle
 * task run, or the task watchdog fires. */
void pf_python_vm_hook(void)
{
    int64_t now = esp_timer_get_time();
    if (now - s_last_yield > 100000) {
        s_last_yield = now;
        vTaskDelay(1);
    }
}

void pf_python_request_stop(void)
{
    s_stop = true;
    if (s_running) {
        mp_sched_keyboard_interrupt();
    }
}

/* ---- running ---- */

static void set_error(pf_run_result_t *res, int err, const char *msg)
{
    res->err = err;
    strlcpy(res->error, msg, sizeof(res->error));
}

static char *read_source(const char *path, size_t *len, pf_run_result_t *res)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_error(res, -ENOENT, "file not found");
        return NULL;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size > SRC_MAX) {
        fclose(f);
        set_error(res, -EINVAL, "source larger than 64 KB");
        return NULL;
    }
    char *buf = malloc(st.st_size + 1);
    if (!buf || fread(buf, 1, st.st_size, f) != (size_t)st.st_size) {
        fclose(f);
        free(buf);
        set_error(res, -ENOMEM, "cannot read file");
        return NULL;
    }
    fclose(f);
    buf[st.st_size] = '\0';
    *len = st.st_size;
    res->file_size = st.st_size;
    return buf;
}

/* sys.argv = [name, args...] */
static void set_argv(int argc, char *argv[])
{
#if MICROPY_PY_SYS_ARGV
    mp_obj_list_init(MP_OBJ_TO_PTR(mp_sys_argv), 0);
    for (int i = 0; i < argc; i++) {
        mp_obj_list_append(mp_sys_argv, mp_obj_new_str(argv[i], strlen(argv[i])));
    }
#else
    (void)argc;
    (void)argv;
#endif
}

void pf_python_run(const char *path, int argc, char *argv[], pf_run_result_t *res)
{
    memset(res, 0, sizeof(*res));
    res->heap_before = free_internal();

    /* GC heap first, while the largest block is still whole (see pf_wasm.c) */
    static const size_t sizes[] = {64 * 1024, 48 * 1024, 32 * 1024};
    size_t heap_size = 0;
    void *heap = NULL;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]) && !heap; i++) {
        heap = heap_caps_malloc(sizes[i], MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        heap_size = sizes[i];
    }
    if (!heap) {
        char msg[80];
        snprintf(msg, sizeof(msg), "not enough memory for Python (largest block %u KB)",
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024));
        set_error(res, -ENOMEM, msg);
        return;
    }

    size_t len = 0;
    char *src = read_source(path, &len, res);
    if (!src) {
        heap_caps_free(heap);
        return;
    }

    pf_crumb_set("py:init");
    volatile int stack_top;
    mp_stack_set_top((void *)&stack_top);
    mp_stack_set_limit(STACK_LIMIT);
    gc_init(heap, (uint8_t *)heap + heap_size);
    mp_init();
    set_argv(argc, argv);
    res->heap_loaded = free_internal();
    ESP_LOGI(TAG, "python heap %u KB, free %u -> %u", (unsigned)(heap_size / 1024),
             (unsigned)res->heap_before, (unsigned)res->heap_loaded);

    s_stop = false;
    s_last_yield = esp_timer_get_time();
    s_running = true;
    int64_t t0 = esp_timer_get_time();
    pf_crumb_set("py:run");

    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qstr_from_str("main.py"), src, len, 0);
        qstr source_name = lex->source_name;
        mp_parse_tree_t tree = mp_parse(lex, MP_PARSE_FILE_INPUT);
        mp_obj_t fun = mp_compile(&tree, source_name, false);
        mp_call_function_0(fun);
        nlr_pop();
    } else {
        mp_obj_t exc = MP_OBJ_FROM_PTR(nlr.ret_val);
        const mp_obj_type_t *type = mp_obj_get_type(exc);
        if (mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(type), MP_OBJ_FROM_PTR(&mp_type_SystemExit))) {
            /* sys.exit(n) / raise SystemExit(n) */
            mp_obj_t code = mp_obj_exception_get_value(exc);
            res->exit_code = code == mp_const_none ? 0 : mp_obj_is_int(code) ? mp_obj_get_int(code) : 1;
        } else if (s_stop && mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(type),
                                                     MP_OBJ_FROM_PTR(&mp_type_KeyboardInterrupt))) {
            set_error(res, -ECANCELED, STOP_MSG);
        } else {
            mp_obj_print_exception(&mp_plat_print, exc);
            /* "NameError: name 'x' isn't defined" as the run's error line */
            vstr_t v;
            vstr_init(&v, 64);
            mp_print_t pr;
            vstr_init_print(&v, 64, &pr);
            mp_obj_print_helper(&pr, exc, PRINT_EXC);
            set_error(res, -EFAULT, vstr_null_terminated_str(&v));
            vstr_clear(&v);
            res->exit_code = 1;
        }
    }
    s_running = false;
    res->run_us = esp_timer_get_time() - t0;
    fflush(stdout);

    pf_crumb_set("py:deinit");
    mp_deinit();
    heap_caps_free(heap);
    free(src);
    res->heap_after = free_internal();
    ESP_LOGI(TAG, "%s finished: exit %d, err %d, %lld us", path, res->exit_code, res->err,
             (long long)res->run_us);
}
