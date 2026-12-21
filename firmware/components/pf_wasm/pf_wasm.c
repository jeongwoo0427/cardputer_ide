/*
 * WebAssembly app runtime: WAMR + ESP-IDF-named native API + minimal WASI.
 *
 * Pointers coming from an app are offsets into its linear memory. Every one
 * is validated before use, and structs are read field by field using the
 * wasm32 layout (pointer = 4 bytes, uint64 = 8-byte aligned), then copied
 * into the real ESP-IDF structs.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "soc/soc.h"
#include "esp_random.h"
#include "wasm_export.h"
#include "pf_wasm.h"
#include "pf_wasm_priv.h"
#include "pf_crumb.h"
#include "pf_board.h"

/* breadcrumb: last thing the app asked the platform to do */
#define CRUMB(name) pf_crumb_set("wasm:" name)

static const char *TAG = "pf_wasm";

#define APP_STACK_SIZE   (8 * 1024)    /* wasm operand/call stack */
#define EXIT_MARKER      "cide:exit"

/* One app runs at a time; this is its context. */
static struct {
    int    argc;
    char **argv;
    int    exit_code;
    bool   exited;
} s_run;

/* Stop requests come from the UI task while the app runs in the runner. */
static portMUX_TYPE s_inst_mux = portMUX_INITIALIZER_UNLOCKED;
static wasm_module_inst_t s_cur_inst;
static volatile bool s_stop;
#define STOP_MSG "stopped by user"

void pf_wasm_request_stop(void)
{
    s_stop = true;
    portENTER_CRITICAL(&s_inst_mux);
    wasm_module_inst_t inst = s_cur_inst;
    portEXIT_CRITICAL(&s_inst_mux);
    if (inst) {
        /* sets an exception the interpreter checks after every native call */
        wasm_runtime_terminate(inst);
    }
}

static size_t free_internal(void)
{
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

/* ---------- helpers for app memory ---------- */

static void *app_ptr(wasm_exec_env_t env, uint32_t off, uint32_t size)
{
    wasm_module_inst_t inst = wasm_runtime_get_module_inst(env);
    if (!wasm_runtime_validate_app_addr(inst, off, size)) {
        return NULL;   /* WAMR already set an out-of-bounds exception */
    }
    return wasm_runtime_addr_app_to_native(inst, off);
}

static void trap(wasm_exec_env_t env, const char *msg)
{
    wasm_runtime_set_exception(wasm_runtime_get_module_inst(env), msg);
}

/* Pins the app must never touch: flash/PSRAM bus and USB (would kill the
 * device or the debug connection). */
static bool pin_forbidden(int gpio)
{
    return (gpio >= 26 && gpio <= 32) || gpio == 19 || gpio == 20 || gpio < 0 || gpio > 48;
}

/* ================= env: ESP-IDF-named API ================= */

/* esp_err_t gpio_config(const gpio_config_t *cfg)  -- wasm32 layout:
 *   0 uint64 pin_bit_mask, 8 int mode, 12 int pull_up_en,
 *   16 int pull_down_en, 20 int intr_type                         */
static int32_t w_gpio_config(wasm_exec_env_t env, uint32_t cfg_off)
{
    CRUMB("gpio_config");
    const uint8_t *p = app_ptr(env, cfg_off, 24);
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    gpio_config_t cfg = {0};
    memcpy(&cfg.pin_bit_mask, p + 0, 8);
    int32_t v;
    memcpy(&v, p + 8, 4);  cfg.mode = (gpio_mode_t)v;
    memcpy(&v, p + 12, 4); cfg.pull_up_en = (gpio_pullup_t)v;
    memcpy(&v, p + 16, 4); cfg.pull_down_en = (gpio_pulldown_t)v;
    memcpy(&v, p + 20, 4); cfg.intr_type = (gpio_int_type_t)v;

    for (int pin = 0; pin < 64; pin++) {
        if ((cfg.pin_bit_mask >> pin) & 1 && pin_forbidden(pin)) {
            ESP_LOGE(TAG, "app tried to configure protected GPIO%d", pin);
            return ESP_ERR_INVALID_ARG;
        }
    }
    return gpio_config(&cfg);
}

static int32_t w_gpio_set_level(wasm_exec_env_t env, int32_t gpio, uint32_t level)
{
    CRUMB("gpio_set_level");
    if (pin_forbidden(gpio)) {
        return ESP_ERR_INVALID_ARG;
    }
    return gpio_set_level((gpio_num_t)gpio, level);
}

static int32_t w_gpio_get_level(wasm_exec_env_t env, int32_t gpio)
{
    CRUMB("gpio_get_level");
    if (pin_forbidden(gpio)) {
        return 0;
    }
    return gpio_get_level((gpio_num_t)gpio);
}

static void w_vTaskDelay(wasm_exec_env_t env, uint32_t ticks)
{
    CRUMB("vTaskDelay");
    /* sleep in slices so a stop request ends long delays quickly */
    while (ticks > 0 && !s_stop) {
        uint32_t step = ticks > 10 ? 10 : ticks;
        vTaskDelay(step);
        ticks -= step;
    }
    if (s_stop) {
        trap(env, STOP_MSG);
    }
}

static uint32_t w_xTaskGetTickCount(wasm_exec_env_t env)
{
    CRUMB("xTaskGetTickCount");
    return xTaskGetTickCount();
}

static int64_t w_esp_timer_get_time(wasm_exec_env_t env)
{
    CRUMB("esp_timer_get_time");
    return esp_timer_get_time();
}

/* Registers: only the peripheral register window, 4-byte aligned. */
static bool reg_allowed(uint32_t addr)
{
    return (addr & 3) == 0 && addr >= 0x60000000u && addr < 0x600D1000u;
}

static uint32_t w_cide_reg_read(wasm_exec_env_t env, uint32_t addr)
{
    CRUMB("cide_reg_read");
    if (!reg_allowed(addr)) {
        trap(env, "REG_READ: address is not a peripheral register");
        return 0;
    }
    return REG_READ(addr);
}

static void w_cide_reg_write(wasm_exec_env_t env, uint32_t addr, uint32_t val)
{
    CRUMB("cide_reg_write");
    if (!reg_allowed(addr)) {
        trap(env, "REG_WRITE: address is not a peripheral register");
        return;
    }
    REG_WRITE(addr, val);
}

/* ESP_ERROR_CHECK failure: print like ESP-IDF does, then stop the app. */
static void w_cide_abort_on_error(wasm_exec_env_t env, int32_t err, const char *file,
                                 int32_t line, const char *expr)
{
    CRUMB("cide_abort_on_error");
    printf("ESP_ERROR_CHECK failed: esp_err_t 0x%lx (%s) at %s:%ld\nexpression: %s\n",
           (long)err, esp_err_to_name(err), file, (long)line, expr);
    fflush(stdout);
    trap(env, "ESP_ERROR_CHECK failed");
}

static NativeSymbol s_env_symbols[] = {
    {"gpio_config",        w_gpio_config,        "(i)i",   NULL},
    {"gpio_set_level",     w_gpio_set_level,     "(ii)i",  NULL},
    {"gpio_get_level",     w_gpio_get_level,     "(i)i",   NULL},
    {"vTaskDelay",         w_vTaskDelay,         "(i)",    NULL},
    {"xTaskGetTickCount",  w_xTaskGetTickCount,  "()i",    NULL},
    {"esp_timer_get_time", w_esp_timer_get_time, "()I",    NULL},
    {"cide_reg_read",       w_cide_reg_read,       "(i)i",   NULL},
    {"cide_reg_write",      w_cide_reg_write,      "(ii)",   NULL},
    {"cide_abort_on_error", w_cide_abort_on_error, "(i$i$)", NULL},
    /* pre-0.9.2 names, so apps built before the rename still load */
    {"cpx_reg_read",        w_cide_reg_read,       "(i)i",   NULL},
    {"cpx_reg_write",       w_cide_reg_write,      "(ii)",   NULL},
    {"cpx_abort_on_error",  w_cide_abort_on_error, "(i$i$)", NULL},
};

/* ================= wasi_snapshot_preview1 (minimal) ================= */

#define WASI_ESUCCESS 0
#define WASI_EBADF    8
#define WASI_EINVAL   28
#define WASI_ENOSYS   52
#define WASI_ESPIPE   70

static int32_t wasi_fd_write(wasm_exec_env_t env, int32_t fd, uint32_t iovs, uint32_t n,
                             uint32_t nwritten_off)
{
    CRUMB("wasi_fd_write");
    uint32_t *nwritten = app_ptr(env, nwritten_off, 4);
    const uint32_t *iov = app_ptr(env, iovs, n * 8);
    if (!nwritten || !iov) {
        return WASI_EINVAL;
    }
    if (pf_wasm_fs_is_file(fd)) {
        return pf_wasm_fs_write(env, fd, iovs, n, nwritten);
    }
    if (fd != 1 && fd != 2) {
        return WASI_EBADF;
    }
    uint32_t total = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t buf = iov[i * 2], len = iov[i * 2 + 1];
        const char *data = app_ptr(env, buf, len);
        if (!data) {
            return WASI_EINVAL;
        }
        fwrite(data, 1, len, stdout);   /* runner task: stdout is the log tee */
        total += len;
    }
    fflush(stdout);
    *nwritten = total;
    return WASI_ESUCCESS;
}

static int32_t wasi_fd_read(wasm_exec_env_t env, int32_t fd, uint32_t iovs, uint32_t n,
                            uint32_t nread_off)
{
    CRUMB("wasi_fd_read");
    uint32_t *nread = app_ptr(env, nread_off, 4);
    if (!nread) {
        return WASI_EINVAL;
    }
    if (pf_wasm_fs_is_file(fd)) {
        return pf_wasm_fs_read(env, fd, iovs, n, nread);
    }
    *nread = 0;   /* no stdin yet */
    return WASI_ESUCCESS;
}

static int32_t wasi_fd_seek(wasm_exec_env_t env, int32_t fd, int64_t off, int32_t whence,
                            uint32_t newoff)
{
    CRUMB("wasi_fd_seek");
    if (pf_wasm_fs_is_file(fd)) {
        return pf_wasm_fs_seek(env, fd, off, whence, newoff);
    }
    return WASI_ESPIPE;
}

static int32_t wasi_fd_close(wasm_exec_env_t env, int32_t fd)
{
    CRUMB("wasi_fd_close");
    if (pf_wasm_fs_is_file(fd)) {
        return pf_wasm_fs_close(fd);
    }
    return WASI_ESUCCESS;
}

/* filestat: 0 dev u64, 8 ino u64, 16 filetype u8, 24 nlink, 32 size, 40/48/56 times */
static int32_t wasi_fd_filestat_get(wasm_exec_env_t env, int32_t fd, uint32_t buf_off)
{
    CRUMB("wasi_fd_filestat_get");
    uint8_t *buf = app_ptr(env, buf_off, 64);
    if (!buf) {
        return WASI_EINVAL;
    }
    if (pf_wasm_fs_is_file(fd)) {
        return pf_wasm_fs_filestat(env, fd, buf);
    }
    if (fd < 0 || fd > 2) {
        return WASI_EBADF;
    }
    memset(buf, 0, 64);
    buf[16] = 2;   /* character device: stdout behaves like a terminal */
    return WASI_ESUCCESS;
}

static int32_t wasi_fd_prestat_get(wasm_exec_env_t env, int32_t fd, uint32_t buf)
{
    CRUMB("wasi_fd_prestat_get");
    return pf_wasm_fs_prestat_get(env, fd, buf);   /* fd 3 = "/" (files under /sdcard) */
}

static int32_t wasi_args_sizes_get(wasm_exec_env_t env, uint32_t argc_off, uint32_t size_off)
{
    CRUMB("wasi_args_sizes_get");
    uint32_t *argc = app_ptr(env, argc_off, 4);
    uint32_t *size = app_ptr(env, size_off, 4);
    if (!argc || !size) {
        return WASI_EINVAL;
    }
    uint32_t total = 0;
    for (int i = 0; i < s_run.argc; i++) {
        total += strlen(s_run.argv[i]) + 1;
    }
    *argc = s_run.argc;
    *size = total;
    return WASI_ESUCCESS;
}

static int32_t wasi_args_get(wasm_exec_env_t env, uint32_t argv_off, uint32_t buf_off)
{
    CRUMB("wasi_args_get");
    uint32_t total = 0;
    for (int i = 0; i < s_run.argc; i++) {
        total += strlen(s_run.argv[i]) + 1;
    }
    uint32_t *argv = app_ptr(env, argv_off, s_run.argc * 4);
    char *buf = app_ptr(env, buf_off, total);
    if (!argv || !buf) {
        return WASI_EINVAL;
    }
    uint32_t pos = 0;
    for (int i = 0; i < s_run.argc; i++) {
        size_t len = strlen(s_run.argv[i]) + 1;
        memcpy(buf + pos, s_run.argv[i], len);
        argv[i] = buf_off + pos;
        pos += len;
    }
    return WASI_ESUCCESS;
}

static int32_t wasi_environ_sizes_get(wasm_exec_env_t env, uint32_t cnt_off, uint32_t size_off)
{
    CRUMB("wasi_environ_sizes_get");
    uint32_t *cnt = app_ptr(env, cnt_off, 4);
    uint32_t *size = app_ptr(env, size_off, 4);
    if (!cnt || !size) {
        return WASI_EINVAL;
    }
    *cnt = 0;
    *size = 0;
    return WASI_ESUCCESS;
}

static int32_t wasi_environ_get(wasm_exec_env_t env, uint32_t a, uint32_t b)
{
    CRUMB("wasi_environ_get");
    return WASI_ESUCCESS;
}

static int32_t wasi_clock_time_get(wasm_exec_env_t env, int32_t id, int64_t precision,
                                   uint32_t out_off)
{
    CRUMB("wasi_clock_time_get");
    uint64_t *out = app_ptr(env, out_off, 8);
    if (!out) {
        return WASI_EINVAL;
    }
    *out = (uint64_t)esp_timer_get_time() * 1000;   /* ns since boot */
    return WASI_ESUCCESS;
}

static int32_t wasi_random_get(wasm_exec_env_t env, uint32_t buf_off, uint32_t len)
{
    CRUMB("wasi_random_get");
    uint8_t *buf = app_ptr(env, buf_off, len);
    if (!buf) {
        return WASI_EINVAL;
    }
    esp_fill_random(buf, len);
    return WASI_ESUCCESS;
}

static void wasi_proc_exit(wasm_exec_env_t env, int32_t code)
{
    CRUMB("wasi_proc_exit");
    s_run.exit_code = code;
    s_run.exited = true;
    trap(env, EXIT_MARKER);
}

static NativeSymbol s_wasi_symbols[] = {
    {"fd_write",          wasi_fd_write,          "(iiii)i", NULL},
    {"fd_read",           wasi_fd_read,           "(iiii)i", NULL},
    {"fd_seek",           wasi_fd_seek,           "(iIii)i", NULL},
    {"fd_close",          wasi_fd_close,          "(i)i",    NULL},
    {"fd_filestat_get",   wasi_fd_filestat_get,   "(ii)i",   NULL},
    {"fd_prestat_get",    wasi_fd_prestat_get,    "(ii)i",   NULL},
    {"args_sizes_get",    wasi_args_sizes_get,    "(ii)i",   NULL},
    {"args_get",          wasi_args_get,          "(ii)i",   NULL},
    {"environ_sizes_get", wasi_environ_sizes_get, "(ii)i",   NULL},
    {"environ_get",       wasi_environ_get,       "(ii)i",   NULL},
    {"clock_time_get",    wasi_clock_time_get,    "(iIi)i",  NULL},
    {"random_get",        wasi_random_get,        "(ii)i",   NULL},
    {"proc_exit",         wasi_proc_exit,         "(i)",     NULL},
};

/* ================= runtime ================= */

/*
 * Allocator handed to WAMR.
 *
 * WAMR's own ESP-IDF port (core/shared/platform/esp-idf/espidf_malloc.c)
 * hides a header in front of each block and re-aligns to 8 bytes. Its
 * os_realloc() recomputes that alignment when realloc() moves the block, but
 * the data was copied at the OLD offset, so the returned pointer can be off
 * by 4 bytes. ESP32 heap blocks are only 4-byte aligned, so this happens on
 * the device (never on a PC, where malloc is 16-byte aligned) and the loader
 * later frees garbage -> LoadProhibited. Found on device in P3.
 *
 * This allocator keeps the size in an 8-byte header and copies on realloc
 * itself, so the data is always where the returned pointer says.
 */
#define WA_HDR 8

static void *wa_malloc(unsigned int size)
{
    uint8_t *blk = NULL;
    if (size >= 60 * 1024) {
        blk = pf_arena_take(size + WA_HDR);          /* the linear memory: the reserved block */
    }
    if (!blk) {
        blk = heap_caps_aligned_alloc(8, size + WA_HDR, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!blk) {
        return NULL;
    }
    *(uint32_t *)blk = size;
    return blk + WA_HDR;
}

static void wa_free(void *ptr)
{
    if (!ptr) {
        return;
    }
    uint8_t *blk = (uint8_t *)ptr - WA_HDR;
    if (pf_arena_owns(blk)) {
        pf_arena_give(blk);
    } else {
        heap_caps_free(blk);
    }
}

static void *wa_realloc(void *ptr, unsigned int size)
{
    if (!ptr) {
        return wa_malloc(size);
    }
    uint32_t old = *(uint32_t *)((uint8_t *)ptr - WA_HDR);
    if (pf_arena_owns((uint8_t *)ptr - WA_HDR) && size + WA_HDR <= PF_ARENA_SIZE) {
        *(uint32_t *)((uint8_t *)ptr - WA_HDR) = size;   /* grows inside the reserved block */
        return ptr;
    }
    void *mem = wa_malloc(size);
    if (!mem) {
        return NULL;   /* like realloc: the old block stays valid */
    }
    memcpy(mem, ptr, old < size ? old : size);
    wa_free(ptr);
    return mem;
}

/*
 * WAMR's ESP-IDF port allocates linear memory with os_mmap() (heap_caps_malloc), not
 * through the allocator above. Wrapped at link time (-Wl,--wrap=os_mmap etc.): a big
 * non-executable mapping gets the block reserved at boot (pf_arena), so a split heap
 * no longer stops an app from starting.
 */
#define WA_PROT_EXEC 4
void *__real_os_mmap(void *hint, size_t size, int prot, int flags, int file);
void __real_os_munmap(void *addr, size_t size);
void *__real_os_mremap(void *old_addr, size_t old_size, size_t new_size);

void *__wrap_os_mmap(void *hint, size_t size, int prot, int flags, int file)
{
    if (!(prot & WA_PROT_EXEC) && size >= 60 * 1024) {
        void *p = pf_arena_take(size);
        if (p) {
            memset(p, 0, size);
            return p;
        }
    }
    return __real_os_mmap(hint, size, prot, flags, file);
}

void __wrap_os_munmap(void *addr, size_t size)
{
    if (pf_arena_owns(addr)) {
        pf_arena_give(addr);
        return;
    }
    __real_os_munmap(addr, size);
}

void *__wrap_os_mremap(void *old_addr, size_t old_size, size_t new_size)
{
    if (!pf_arena_owns(old_addr)) {
        return __real_os_mremap(old_addr, old_size, new_size);
    }
    if (new_size <= PF_ARENA_SIZE) {               /* memory.grow inside the block */
        if (new_size > old_size) {
            memset((uint8_t *)old_addr + old_size, 0, new_size - old_size);
        }
        return old_addr;
    }
    void *p = __real_os_mmap(NULL, new_size, 0, 0, -1);
    if (p) {
        memcpy(p, old_addr, old_size);
        pf_arena_give(old_addr);
    }
    return p;
}

/* for pf_wasm_dev.c (the device API imports) */
void *pf_wasm_app_ptr(wasm_exec_env_t env, uint32_t off, uint32_t size) { return app_ptr(env, off, size); }
void pf_wasm_trap(wasm_exec_env_t env, const char *msg) { trap(env, msg); }
bool pf_wasm_stopping(void) { return s_stop; }

void pf_wasm_init(void)
{
    pf_arena_init();
    RuntimeInitArgs args = {0};
    args.mem_alloc_type = Alloc_With_Allocator;
    args.mem_alloc_option.allocator.malloc_func = (void *)wa_malloc;
    args.mem_alloc_option.allocator.realloc_func = (void *)wa_realloc;
    args.mem_alloc_option.allocator.free_func = (void *)wa_free;
    if (!wasm_runtime_full_init(&args)) {
        ESP_LOGE(TAG, "WAMR init failed");
        return;
    }
    wasm_runtime_register_natives("env", s_env_symbols,
                                  sizeof(s_env_symbols) / sizeof(s_env_symbols[0]));
    pf_wasm_dev_register();
    pf_wasm_fs_register();
    pf_wasm_net_register();
    pf_wasm_parts_register();
    wasm_runtime_register_natives("wasi_snapshot_preview1", s_wasi_symbols,
                                  sizeof(s_wasi_symbols) / sizeof(s_wasi_symbols[0]));
    ESP_LOGI(TAG, "WAMR ready (%u env + %u wasi functions)",
             (unsigned)(sizeof(s_env_symbols) / sizeof(s_env_symbols[0])),
             (unsigned)(sizeof(s_wasi_symbols) / sizeof(s_wasi_symbols[0])));
}

static void set_error(pf_run_result_t *res, int err, const char *msg)
{
    res->err = err;
    strlcpy(res->error, msg, sizeof(res->error));
}

/* WebAssembly memory pages the module asks for at start (memory section). */
static uint32_t wasm_initial_pages(const uint8_t *b, size_t n)
{
    size_t i = 8;
    while (i < n) {
        uint8_t id = b[i++];
        uint32_t len = 0;
        for (int sh = 0; i < n && sh < 35; sh += 7) {
            uint8_t x = b[i++];
            len |= (uint32_t)(x & 0x7f) << sh;
            if (!(x & 0x80)) {
                break;
            }
        }
        if (id == 5 && i + 2 < n) {          /* memory: count, flags, min */
            size_t j = i + 2;
            uint32_t min = 0;
            for (int sh = 0; j < n && sh < 35; sh += 7) {
                uint8_t x = b[j++];
                min |= (uint32_t)(x & 0x7f) << sh;
                if (!(x & 0x80)) {
                    break;
                }
            }
            return min;
        }
        i += len;
    }
    return 1;
}

void pf_wasm_run(const char *path, int argc, char *argv[], pf_run_result_t *res)
{
    memset(res, 0, sizeof(*res));
    res->heap_before = free_internal();
    void *reserve = NULL;

    FILE *f = fopen(path, "rb");
    if (!f) {
        set_error(res, -ENOENT, "file not found");
        return;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size <= 0 || st.st_size > 256 * 1024) {
        fclose(f);
        set_error(res, -EINVAL, "empty or larger than 256KB");
        return;
    }
    res->file_size = st.st_size;
    uint8_t *buf = malloc(st.st_size);   /* must live until the module is unloaded */
    if (!buf || fread(buf, 1, st.st_size, f) != (size_t)st.st_size) {
        fclose(f);
        free(buf);
        set_error(res, -ENOMEM, "cannot read file");
        return;
    }
    fclose(f);

    /*
     * The app's linear memory (64 KB per page) must be one contiguous block.
     * With Wi-Fi on, ~150 KB is free but the module loader's many small
     * allocations can split the largest block, and instantiate then fails
     * with "allocate linear memory failed" (P6 finding). So take that block
     * now, load the module around it, and hand it back just before
     * instantiate allocates the linear memory.
     */
    uint32_t pages = wasm_initial_pages(buf, st.st_size);
    size_t want = (size_t)pages * 65536 + 4096;
    bool arena_ok = pf_arena_available(want + 64);    /* instantiate takes it via wa_malloc */
    if (!arena_ok) {
        reserve = heap_caps_malloc(want, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (!arena_ok && !reserve) {
        char msg[128];
        snprintf(msg, sizeof(msg), "not enough memory: app needs %u KB in one piece; %u KB free, largest piece %u KB",
                 (unsigned)(want / 1024), (unsigned)(free_internal() / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024));
        free(buf);
        set_error(res, -ENOMEM, msg);
        ESP_LOGE(TAG, "%s", msg);
        return;
    }

    char err[128] = "";
    int64_t t0 = esp_timer_get_time();
    pf_crumb_set("wasm:load");
    wasm_module_t module = wasm_runtime_load(buf, st.st_size, err, sizeof(err));
    wasm_module_inst_t inst = NULL;
    wasm_exec_env_t exec = NULL;
    if (!module) {
        ESP_LOGE(TAG, "load failed: %s", err);
        set_error(res, -EINVAL, err);
        goto out;
    }
    pf_crumb_set("wasm:instantiate");
    heap_caps_free(reserve);
    reserve = NULL;
    inst = wasm_runtime_instantiate(module, APP_STACK_SIZE, 0, err, sizeof(err));
    if (!inst) {
        ESP_LOGE(TAG, "instantiate failed: %s", err);
        set_error(res, -ENOMEM, err);
        goto out;
    }
    pf_crumb_set("wasm:exec_env");
    exec = wasm_runtime_get_exec_env_singleton(inst);   /* the one instantiate sized; a second would cost 8 KB */
    wasm_function_inst_t start = wasm_runtime_lookup_function(inst, "_start");
    if (!exec || !start) {
        set_error(res, -EINVAL, start ? "no memory for exec env" : "no _start export");
        goto out;
    }
    res->load_us = esp_timer_get_time() - t0;
    res->heap_loaded = free_internal();
    ESP_LOGI(TAG, "loaded %s (%u bytes) in %lld us, heap %u -> %u", path,
             (unsigned)st.st_size, (long long)res->load_us,
             (unsigned)res->heap_before, (unsigned)res->heap_loaded);

    memset(&s_run, 0, sizeof(s_run));
    s_run.argc = argc;
    s_run.argv = argv;
    s_stop = false;
    portENTER_CRITICAL(&s_inst_mux);
    s_cur_inst = inst;
    portEXIT_CRITICAL(&s_inst_mux);

    t0 = esp_timer_get_time();
    pf_crumb_set("wasm:run");
    bool ok = wasm_runtime_call_wasm(exec, start, 0, NULL);
    res->run_us = esp_timer_get_time() - t0;
    fflush(stdout);
    portENTER_CRITICAL(&s_inst_mux);
    s_cur_inst = NULL;
    portEXIT_CRITICAL(&s_inst_mux);

    const char *exc = wasm_runtime_get_exception(inst);
    if (s_run.exited) {
        res->exit_code = s_run.exit_code;      /* normal exit via proc_exit */
    } else if (s_stop) {
        set_error(res, -ECANCELED, STOP_MSG);
    } else if (!ok && exc) {
        /* WAMR prefixes messages with "Exception: " */
        const char *msg = strncmp(exc, "Exception: ", 11) == 0 ? exc + 11 : exc;
        ESP_LOGW(TAG, "app trapped: %s", msg);
        set_error(res, -EFAULT, msg);
    }

out:
    pf_crumb_set("wasm:unload");
    pf_wasm_fs_reset();        /* files the app left open */
    heap_caps_free(reserve);   /* load failed before instantiate */
    /* the singleton exec env goes with the instance */
    if (inst) {
        wasm_runtime_deinstantiate(inst);
    }
    if (module) {
        wasm_runtime_unload(module);
    }
    free(buf);
    res->heap_after = free_internal();
    ESP_LOGI(TAG, "%s finished: exit %d, err %d, %lld us, heap after %u (%+d)", path,
             res->exit_code, res->err, (long long)res->run_us, (unsigned)res->heap_after,
             (int)res->heap_after - (int)res->heap_before);
}
