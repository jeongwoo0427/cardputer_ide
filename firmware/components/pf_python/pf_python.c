/*
 * Python apps: MicroPython (embed port) running a source file from the SD
 * card in the app runner task. Each run gets a fresh interpreter and its
 * own GC heap, freed afterwards, so nothing is held while no app runs.
 *
 * Errors print a normal traceback ("File "main.py", line N") to the log,
 * which the web IDE uses to mark the line. Stop = KeyboardInterrupt.
 *
 * An app is one file in CardputerIDE/apps. The IDE's build step bundles main.py and
 * the local modules it imports into it:
 *     #@cide-bundle 1
 *     #@cide-module main.py
 *     ...
 *     #@cide-module util.py
 *     ...
 * "import util" then loads that part (mp_import_stat / mp_lexer_new_from_file
 * below), so tracebacks name the original file and line. A plain .py file
 * without the header is a one-module app.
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
#include "pf_py_dev.h"
#include "xtensa/hal.h"
#include "pf_crumb.h"
#include "pf_board.h"
#include "pf_python.h"

#include "py/compile.h"
#include "py/gc.h"
#include "py/lexer.h"
#include "py/mperrno.h"
#include "py/nlr.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "py/builtin.h"
#include "py/reader.h"

static const char *TAG = "pf_python";

#define SRC_MAX        (64 * 1024)
#define STACK_LIMIT    (10 * 1024)     /* runner stack is 16 KB; keep a margin for C calls */
#define STOP_MSG       "stopped by user"

#define MAX_MODULES 24

typedef struct {
    char name[33];          /* "util.py" */
    const char *src;
    size_t len;
} bundle_mod_t;

static bundle_mod_t s_mods[MAX_MODULES];
static int s_nmods;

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

bool pf_py_stopping(void)
{
    return s_stop;
}

void pf_python_request_stop(void)
{
    s_stop = true;
    if (s_running) {
        mp_sched_keyboard_interrupt();
    }
}

/* ---- bundle ---- */

/* "#@cide-<word>" (or the pre-0.9.2 "#@cpx-<word>") at p: length of the marker, 0 if none */
static size_t marker(const char *p, size_t n, const char *word)
{
    static const char *const pre[] = {"#@cide-", "#@cpx-"};
    for (int i = 0; i < 2; i++) {
        size_t a = strlen(pre[i]), b = strlen(word);
        if (n >= a + b && strncmp(p, pre[i], a) == 0 && strncmp(p + a, word, b) == 0) {
            return a + b;
        }
    }
    return 0;
}

/* Split a bundle into modules (in place: the text stays in the source buffer). */
static void parse_bundle(const char *buf, size_t len)
{
    s_nmods = 0;
    if (!marker(buf, len, "bundle")) {
        strlcpy(s_mods[0].name, "main.py", sizeof(s_mods[0].name));
        s_mods[0].src = buf;
        s_mods[0].len = len;
        s_nmods = 1;
        return;
    }
    const char *end = buf + len, *p = buf;
    while (p < end) {
        const char *nl = memchr(p, '\n', end - p);
        const char *next = nl ? nl + 1 : end;
        size_t ml = marker(p, end - p, "module ");
        if (ml && (size_t)(end - p) > ml && s_nmods < MAX_MODULES) {
            bundle_mod_t *m = &s_mods[s_nmods++];
            size_t nl_len = (nl ? nl : end) - (p + ml);
            while (nl_len && (p[ml + nl_len - 1] == '\r' || p[ml + nl_len - 1] == ' ')) {
                nl_len--;
            }
            snprintf(m->name, sizeof(m->name), "%.*s", (int)nl_len, p + ml);
            m->src = next;
            m->len = 0;
        } else if (s_nmods) {
            s_mods[s_nmods - 1].len = next - s_mods[s_nmods - 1].src;
        }
        p = next;
    }
}

static const bundle_mod_t *find_module(const char *path)
{
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
    }
    while (*path == '/') {
        path++;
    }
    for (int i = 0; i < s_nmods; i++) {
        if (strcmp(s_mods[i].name, path) == 0) {
            return &s_mods[i];
        }
    }
    return NULL;
}

/* MicroPython asks "is <path> a file/dir?" for each import candidate */
/* open() / os on the SD card: os.mount(os.VfsPosix('/sdcard'), '/sdcard'), os.chdir('/sdcard').
 * Through the C API, so the app's globals don't get an "os". */
static void mount_sd(void)
{
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_obj_t os = mp_import_name(MP_QSTR_os, mp_const_none, MP_OBJ_NEW_SMALL_INT(0));
        mp_obj_t path = mp_obj_new_str("/sdcard", 7);
        mp_obj_t vfs = mp_call_function_1(mp_load_attr(os, MP_QSTR_VfsPosix), path);
        mp_call_function_2(mp_load_attr(os, MP_QSTR_mount), vfs, path);
        mp_call_function_1(mp_load_attr(os, MP_QSTR_chdir), path);
        nlr_pop();
    } else {
        ESP_LOGW(TAG, "SD card not available to the app");
    }
}

/* MICROPY_VFS routes imports through mp_vfs_import_stat: wrapped (CMakeLists --wrap) so
 * imports still resolve inside the app bundle only, never on the SD card */
mp_import_stat_t __wrap_mp_vfs_import_stat(const char *path)
{
    return find_module(path) ? MP_IMPORT_STAT_FILE : MP_IMPORT_STAT_NO_EXIST;
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename)
{
    const bundle_mod_t *m = find_module(qstr_str(filename));
    if (!m) {
        mp_raise_OSError(MP_ENOENT);
    }
    return mp_lexer_new_from_str_len(filename, m->src, m->len, 0);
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
    size_t heap_size = 64 * 1024;
    void *heap = pf_arena_take(heap_size);      /* the block reserved at boot */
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
        pf_arena_owns(heap) ? pf_arena_give(heap) : heap_caps_free(heap);
        return;
    }

    pf_crumb_set("py:init");
    volatile int stack_top;
    mp_stack_set_top((void *)&stack_top);
    mp_stack_set_limit(STACK_LIMIT);
    gc_init(heap, (uint8_t *)heap + heap_size);
    mp_init();
    set_argv(argc, argv);
#if MICROPY_PY_SYS_PATH
    mp_obj_list_append(mp_sys_path, MP_OBJ_NEW_QSTR(MP_QSTR_));   /* "" = the bundle */
#endif
    parse_bundle(src, len);
    const bundle_mod_t *main_mod = find_module("main.py");
    if (!main_mod) {
        main_mod = &s_mods[0];   /* bundle without main.py: run the first module */
    }
    res->heap_loaded = free_internal();
    ESP_LOGI(TAG, "python heap %u KB, free %u -> %u", (unsigned)(heap_size / 1024),
             (unsigned)res->heap_before, (unsigned)res->heap_loaded);

    s_stop = false;
    pf_py_dev_reset();
    mount_sd();
    s_last_yield = esp_timer_get_time();
    s_running = true;
    int64_t t0 = esp_timer_get_time();
    pf_crumb_set("py:run");

    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(qstr_from_str(main_mod->name), main_mod->src,
                                                    main_mod->len, 0);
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
    gc_sweep_all();                 /* finalisers: files the app left open are flushed and closed */
    mp_deinit();
    pf_arena_owns(heap) ? pf_arena_give(heap) : heap_caps_free(heap);
    free(src);
    res->heap_after = free_internal();
    ESP_LOGI(TAG, "%s finished: exit %d, err %d, %lld us", path, res->exit_code, res->err,
             (long long)res->run_us);
}
