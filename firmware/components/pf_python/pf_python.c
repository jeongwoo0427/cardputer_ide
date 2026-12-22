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
#include "freertos/message_buffer.h"
#include "freertos/semphr.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "pf_py_dev.h"
#include "pf_appapi.h"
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
#include "py/repl.h"
#include "py/mpstate.h"
#include "genhdr/mpversion.h"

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

/* GC heap first, while the largest block is still whole (see pf_wasm.c) */
static void *heap_take(size_t *heap_size, pf_run_result_t *res)
{
    static const size_t sizes[] = {64 * 1024, 48 * 1024, 32 * 1024};
    *heap_size = 64 * 1024;
    void *heap = pf_arena_take(*heap_size);      /* the block reserved at boot */
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]) && !heap; i++) {
        heap = heap_caps_malloc(sizes[i], MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        *heap_size = sizes[i];
    }
    if (!heap) {
        char msg[80];
        snprintf(msg, sizeof(msg), "not enough memory for Python (largest block %u KB)",
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024));
        set_error(res, -ENOMEM, msg);
    }
    return heap;
}

static void heap_give(void *heap)
{
    pf_arena_owns(heap) ? pf_arena_give(heap) : heap_caps_free(heap);
}

static void py_start(void *heap, size_t heap_size, volatile int *stack_top)
{
    pf_crumb_set("py:init");
    mp_stack_set_top((void *)stack_top);
    mp_stack_set_limit(STACK_LIMIT);
    gc_init(heap, (uint8_t *)heap + heap_size);
    mp_init();
}

static void py_finish(void)
{
    pf_crumb_set("py:deinit");
    gc_sweep_all();                 /* finalisers: files the app left open are flushed and closed */
    mp_deinit();
}

/* "NameError: name 'x' isn't defined" as the run's error line */
static void exc_to_error(mp_obj_t exc, pf_run_result_t *res)
{
    vstr_t v;
    vstr_init(&v, 64);
    mp_print_t pr;
    vstr_init_print(&v, 64, &pr);
    mp_obj_print_helper(&pr, exc, PRINT_EXC);
    set_error(res, -EFAULT, vstr_null_terminated_str(&v));
    vstr_clear(&v);
}

void pf_python_run(const char *path, int argc, char *argv[], pf_run_result_t *res)
{
    memset(res, 0, sizeof(*res));
    res->heap_before = free_internal();

    size_t heap_size;
    void *heap = heap_take(&heap_size, res);
    if (!heap) {
        return;
    }

    size_t len = 0;
    char *src = read_source(path, &len, res);
    if (!src) {
        heap_give(heap);
        return;
    }

    volatile int stack_top;
    py_start(heap, heap_size, &stack_top);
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
            exc_to_error(exc, res);
            res->exit_code = 1;
        }
    }
    s_running = false;
    res->run_us = esp_timer_get_time() - t0;
    fflush(stdout);

    py_finish();
    heap_give(heap);
    free(src);
    res->heap_after = free_internal();
    ESP_LOGI(TAG, "%s finished: exit %d, err %d, %lld us", path, res->exit_code, res->err,
             (long long)res->run_us);
}

/* ---- REPL ----
 * Lines come in through a message buffer (from the device's Python screen or the WebIDE);
 * the transcript (prompt, the line, results) goes to stdout, like an app's output.
 * "\x03" cancels the statement being typed; pf_python_repl_interrupt() stops running code. */

#define REPL_IN_SIZE 1024
static MessageBufferHandle_t s_repl_in;
static volatile bool s_repl_busy;           /* running a statement */
static volatile bool s_repl_waiting;        /* waiting for a line */
static volatile bool s_repl_drew;           /* a statement drew on the screen */
/* Tab completion is answered by the REPL thread while it waits for a line */
static SemaphoreHandle_t s_compl_done;
static char *volatile s_compl_req;
static char *s_compl_out;
static size_t s_compl_out_len;

bool pf_python_repl_input(const char *line)
{
    MessageBufferHandle_t mb = s_repl_in;
    size_t n = strlen(line);
    if (!mb || n >= REPL_IN_SIZE / 2) {
        return false;
    }
    return xMessageBufferSend(mb, line, n, pdMS_TO_TICKS(500)) == n;   /* waits while code runs */
}

void pf_python_repl_interrupt(void)
{
    if (s_repl_busy) {
        mp_sched_keyboard_interrupt();
    } else {
        pf_python_repl_input("\x03");
    }
}

bool pf_python_repl_active(void)
{
    return s_repl_in != NULL;
}

bool pf_python_repl_idle(void)
{
    return s_repl_waiting;
}

bool pf_python_repl_take_drew(void)
{
    bool d = s_repl_drew;
    s_repl_drew = false;
    return d;
}

/* Completion for the text before the cursor: out = what to insert, then (after a '\n')
 * the candidates when there are several. Only while the REPL waits for a line. */
bool pf_python_repl_complete(const char *text, char *out, size_t out_len)
{
    if (!s_repl_waiting || !s_compl_done || s_compl_req) {
        return false;
    }
    s_compl_out = out;
    s_compl_out_len = out_len;
    out[0] = 0;
    xSemaphoreTake(s_compl_done, 0);
    s_compl_req = (char *)text;
    bool ok = xSemaphoreTake(s_compl_done, pdMS_TO_TICKS(500)) == pdTRUE;
    s_compl_req = NULL;
    return ok;
}

/* A plain word (no "."): the REPL's globals and the builtins that start with it
 * (mp_repl_autocomplete only looks at the globals): the common part to insert, and the names. */
static bool complete_top(const char *text, vstr_t *ins, vstr_t *list)
{
    const char *w = text + strlen(text);
    while (w > text && (unichar_isalpha(w[-1]) || unichar_isdigit(w[-1]) || w[-1] == '_')) {
        w--;
    }
    if ((w > text && w[-1] == '.') || !*w || !strncmp(text, "import ", 7) || !strncmp(text, "from ", 5)) {
        return false;                           /* an attribute, a module, or nothing typed */
    }
    size_t wl = strlen(w);
    const mp_map_t *maps[2] = {&mp_globals_get()->map, &mp_module_builtins.globals->map};
    const char *first = NULL;
    size_t common = 0;
    for (size_t i = 0, m = 0; m < 2; i++) {
        const mp_map_t *map = maps[m];
        if (i >= map->alloc) {
            m++;
            i = (size_t)-1;
            continue;
        }
        if (!mp_map_slot_is_filled(map, i) || !mp_obj_is_qstr(map->table[i].key)) {
            continue;
        }
        size_t n;
        const char *name = (const char *)qstr_data(MP_OBJ_QSTR_VALUE(map->table[i].key), &n);
        if (n < wl || strncmp(name, w, wl) || (name[0] == '_' && w[0] != '_')) {
            continue;
        }
        if (m == 1 && mp_map_lookup((mp_map_t *)maps[0], map->table[i].key, MP_MAP_LOOKUP)) {
            continue;                           /* already listed from the globals */
        }
        if (!first) {
            first = name;
            common = n;
        } else {
            size_t j = wl;
            while (j < common && j < n && first[j] == name[j]) {
                j++;
            }
            common = j;
        }
        vstr_printf(list, "%s%s", list->len ? " " : "", name);
    }
    if (first && common > wl) {
        vstr_add_strn(ins, first + wl, common - wl);
    }
    if (first && !strchr(vstr_null_terminated_str(list), ' ')) {
        vstr_reset(list);                       /* one name: nothing to list */
    }
    return true;
}

static void repl_do_complete(void)
{
    const char *text = s_compl_req;
    vstr_t list;
    vstr_init(&list, 64);
    mp_print_t pr;
    vstr_init_print(&list, 64, &pr);
    vstr_t ins;
    vstr_init(&ins, 16);
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        if (complete_top(text, &ins, &list)) {
            nlr_pop();
            goto done;
        }
        const char *compl = NULL;
        size_t n = mp_repl_autocomplete(text, strlen(text), &pr, &compl);
        if (compl) {
            vstr_add_strn(&ins, compl, n);
        }
        /* the list as words: MicroPython lays it out in columns */
        char *l = vstr_null_terminated_str(&list), *o = l;
        for (char *c = l; *c; c++) {
            if (*c == ' ' || *c == '\n') {
                if (o > l && o[-1] != ' ') {
                    *o++ = ' ';
                }
            } else {
                *o++ = *c;
            }
        }
        while (o > l && o[-1] == ' ') {
            o--;
        }
        list.len = o - l;
        nlr_pop();
    }
done:
    snprintf(s_compl_out, s_compl_out_len, "%s\n%s", vstr_null_terminated_str(&ins), vstr_null_terminated_str(&list));
    vstr_clear(&ins);
    vstr_clear(&list);
    xSemaphoreGive(s_compl_done);
}

/* Wait for a line: 0 = got one, 1 = stop the REPL */
static int repl_read(char *buf, size_t cap, size_t *len)
{
    s_repl_waiting = true;
    while (!s_stop) {
        if (s_compl_req) {
            repl_do_complete();
        }
        size_t n = xMessageBufferReceive(s_repl_in, buf, cap - 1, pdMS_TO_TICKS(50));
        if (n) {
            buf[n] = 0;
            *len = n;
            s_repl_waiting = false;
            return 0;
        }
    }
    s_repl_waiting = false;
    return 1;
}

static void repl_exec(const char *src, size_t len)
{
    s_last_yield = esp_timer_get_time();
    s_repl_busy = true;
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(MP_QSTR__lt_stdin_gt_, src, len, 0);
        qstr source_name = lex->source_name;
        mp_parse_tree_t tree = mp_parse(lex, MP_PARSE_SINGLE_INPUT);
        mp_obj_t fun = mp_compile(&tree, source_name, true);
        mp_call_function_0(fun);
        nlr_pop();
    } else {
        mp_obj_t exc = MP_OBJ_FROM_PTR(nlr.ret_val);
        if (!(s_stop && mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(mp_obj_get_type(exc)),
                                                MP_OBJ_FROM_PTR(&mp_type_KeyboardInterrupt)))) {
            mp_obj_print_exception(&mp_plat_print, exc);
        }
    }
    s_repl_drew = pf_appapi_repl_pause() || s_repl_drew;
    s_repl_busy = false;
    /* an interrupt that arrived just after the statement ended: drop it */
    MP_STATE_MAIN_THREAD(mp_pending_exception) = MP_OBJ_NULL;
    fflush(stdout);
}

void pf_python_repl(pf_run_result_t *res)
{
    memset(res, 0, sizeof(*res));
    res->heap_before = free_internal();
    size_t heap_size;
    void *heap = heap_take(&heap_size, res);
    if (!heap) {
        return;
    }
    s_compl_done = xSemaphoreCreateBinary();
    MessageBufferHandle_t mb = xMessageBufferCreate(REPL_IN_SIZE);
    vstr_t code;
    char *line = malloc(REPL_IN_SIZE / 2 + 1);
    if (!mb || !s_compl_done || !line) {
        set_error(res, -ENOMEM, "not enough memory for the REPL");
        goto out;
    }
    volatile int stack_top;
    py_start(heap, heap_size, &stack_top);
    res->heap_loaded = free_internal();
    s_stop = false;
    pf_py_dev_reset();
    mount_sd();
    s_running = true;
    s_repl_in = mb;
    int64_t t0 = esp_timer_get_time();
    pf_crumb_set("py:repl");
    printf("MicroPython %s, %u KB heap\nTab completes, Ctrl+C stops, Esc leaves\n",
           MICROPY_VERSION_STRING, (unsigned)(heap_size / 1024));

    vstr_init(&code, 64);
    while (!s_stop) {
        printf(code.len ? "... " : ">>> ");
        fflush(stdout);
        size_t n;
        if (repl_read(line, REPL_IN_SIZE / 2 + 1, &n)) {
            break;
        }
        if (line[0] == 0x03) {                  /* Ctrl+C at the prompt */
            printf("^C\n");
            vstr_reset(&code);
            continue;
        }
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = 0;
        }
        printf("%s\n", line);
        if (code.len) {
            vstr_add_byte(&code, '\n');
        }
        vstr_add_strn(&code, line, n);
        if (mp_repl_continue_with_input(vstr_null_terminated_str(&code))) {
            continue;
        }
        repl_exec(code.buf, code.len);
        vstr_reset(&code);
        gc_collect();
    }
    vstr_clear(&code);
    s_repl_in = NULL;
    vTaskDelay(pdMS_TO_TICKS(20));              /* a sender in progress finishes */
    s_running = false;
    res->run_us = esp_timer_get_time() - t0;
    if (s_stop) {
        set_error(res, -ECANCELED, STOP_MSG);
    }
    fflush(stdout);
    py_finish();
out:
    free(line);
    if (mb) {
        vMessageBufferDelete(mb);
    }
    if (s_compl_done) {
        vSemaphoreDelete(s_compl_done);
        s_compl_done = NULL;
    }
    heap_give(heap);
    res->heap_after = free_internal();
}
