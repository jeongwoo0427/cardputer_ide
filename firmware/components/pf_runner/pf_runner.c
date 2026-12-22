/*
 * App runner: runs one app at a time (WebAssembly, Python or ELF) on its own thread.
 * The thread (16 KB stack) exists only while an app runs: submit() starts it and it
 * ends with the app, so the memory is free the rest of the time.
 * The app's printf is captured by pointing the thread's stdout at a tee FILE.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include <pthread.h>
#include <sys/stat.h>
#include "esp_pthread.h"
#include "pf_log.h"
#include "pf_appapi.h"
#include "pf_runner.h"
#include "pf_wasm.h"
#include "pf_python.h"
#include "pf_crumb.h"
#include "pf_board.h"

static const char *TAG = "pf_runner";

#define ARGS_MAX     128
#define ARGV_MAX     8
#define RUNNER_STACK 16384
#define RUNNER_PRIO  5

typedef struct {
    uint32_t run_id;
    char     app[PF_APP_NAME_MAX + 1];
    char     args[ARGS_MAX];
    bool     scratch;          /* the build is in PF_RUN_DIR (IDE Run), not installed */
    bool     repl;             /* the Python REPL, not an app */
} run_req_t;

static run_req_t s_req;            /* the run in progress (one at a time) */
static pf_runner_status_t s_status;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

bool pf_app_name_valid(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n > PF_APP_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

void pf_runner_request_stop(void)
{
    pf_runner_status_t st;
    pf_runner_get_status(&st);
    if (st.state == PF_RUN_RUNNING) {
        ESP_LOGW(TAG, "stop requested for %s", st.app);
        pf_wasm_request_stop();   /* ELF apps can't be stopped; caller falls back to reboot */
        pf_python_request_stop();
    }
}

pf_app_kind_t pf_app_find_in(const char *dir, const char *name, char *path, size_t len)
{
    struct stat st;
    snprintf(path, len, "%s/%s.wasm", dir, name);
    if (stat(path, &st) == 0) {
        return PF_APP_WASM;
    }
    snprintf(path, len, "%s/%s.py", dir, name);
    if (stat(path, &st) == 0) {
        return PF_APP_PY;
    }
    snprintf(path, len, "%s/%s.elf", dir, name);
    if (stat(path, &st) == 0) {
        return PF_APP_ELF;
    }
    return PF_APP_NONE;
}

pf_app_kind_t pf_app_find(const char *name, char *path, size_t len)
{
    return pf_app_find_in(PF_APP_DIR, name, path, len);
}

void pf_runner_get_status(pf_runner_status_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_mux);
}

static void *runner_thread(void *arg);

static esp_err_t submit(const char *app, const char *args, bool scratch, bool repl, uint32_t *run_id)
{
    if (!pf_app_name_valid(app)) {
        return ESP_ERR_INVALID_ARG;
    }
    run_req_t req = {0};
    strlcpy(req.app, app, sizeof(req.app));
    req.scratch = scratch;
    req.repl = repl;
    if (args) {
        strlcpy(req.args, args, sizeof(req.args));
    }

    portENTER_CRITICAL(&s_mux);
    if (s_status.state != PF_RUN_IDLE) {
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_INVALID_STATE;
    }
    s_status.state = PF_RUN_RUNNING;   /* claim now so a 2nd submit is refused */
    s_status.run_id++;
    req.run_id = s_status.run_id;
    strlcpy(s_status.app, app, sizeof(s_status.app));
    portEXIT_CRITICAL(&s_mux);

    if (run_id) {
        *run_id = req.run_id;
    }
    s_req = req;
    esp_pthread_cfg_t cfg = esp_pthread_get_default_config();
    cfg.stack_size = RUNNER_STACK;
    cfg.prio = RUNNER_PRIO;
    cfg.thread_name = "pf_runner";
    esp_pthread_set_cfg(&cfg);
    pthread_t th;
    if (pthread_create(&th, NULL, runner_thread, NULL) != 0) {
        /* no 16 KB block free: report it as this run's result */
        ESP_LOGE(TAG, "no memory for the app thread (%u KB stack, largest free block %u B)",
                 RUNNER_STACK / 1024, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        portENTER_CRITICAL(&s_mux);
        memset(&s_status.last, 0, sizeof(s_status.last));
        s_status.last.err = ESP_ERR_NO_MEM;
        strlcpy(s_status.last.error, "not enough memory to start the app", sizeof(s_status.last.error));
        s_status.has_last = true;
        s_status.done_id = req.run_id;
        s_status.state = PF_RUN_IDLE;
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_NO_MEM;
    }
    pthread_detach(th);
    return ESP_OK;
}

esp_err_t pf_runner_submit(const char *app, const char *args, uint32_t *run_id)
{
    return submit(app, args, false, false, run_id);
}

esp_err_t pf_runner_submit_scratch(const char *app, const char *args, uint32_t *run_id)
{
    return submit(app, args, true, false, run_id);
}

esp_err_t pf_runner_submit_repl(uint32_t *run_id)
{
    return submit(PF_REPL_APP, NULL, false, true, run_id);
}

static int split_args(char *app, char *args, char *argv[], int max)
{
    int argc = 0;
    argv[argc++] = app;
    char *save = NULL;
    for (char *tok = strtok_r(args, " \t\r\n", &save);
         tok && argc < max - 1;
         tok = strtok_r(NULL, " \t\r\n", &save)) {
        argv[argc++] = tok;
    }
    argv[argc] = NULL;
    return argc;
}

/* Runs as a pthread: WAMR calls pthread_self(), which ESP-IDF only
 * supports in threads made by pthread_create (found on device, P3). */
static void *runner_thread(void *arg)
{
    /* Capture printf from the app running on this thread. */
    FILE *console = stdout;
    FILE *tee = pf_log_tee_open(console);
    if (tee) {
        stdout = tee;
    } else {
        ESP_LOGW(TAG, "stdout tee unavailable; app printf goes to USB only");
    }

    run_req_t req = s_req;
    {
        pf_power_wake();            /* screen on for the app (also when started from the IDE) */

        char path[64] = "Python REPL";
        pf_app_kind_t kind = req.repl ? PF_APP_PY
                             : pf_app_find_in(req.scratch ? PF_RUN_DIR : PF_APP_DIR, req.app, path, sizeof(path));
        char *argv[ARGV_MAX + 1];
        int argc = split_args(req.app, req.args, argv, ARGV_MAX + 1);

        printf("\n=== run #%lu: %s ===\n", (unsigned long)req.run_id, path);
        pf_run_result_t res;
        char crumb[48];
        snprintf(crumb, sizeof(crumb), "run:%s", req.app);
        pf_crumb_set(crumb);
        if (req.repl) {
            pf_python_repl(&res);
        } else if (kind == PF_APP_WASM) {
            pf_wasm_run(path, argc, argv, &res);
        } else if (kind == PF_APP_PY) {
            pf_python_run(path, argc, argv, &res);
        } else if (kind == PF_APP_ELF) {
            pf_loader_run(path, argc, argv, &res);
        } else {
            memset(&res, 0, sizeof(res));
            res.err = -2;
            strlcpy(res.error, "no such app", sizeof(res.error));
        }
        pf_appapi_reset();           /* display, keyboard, I2C, PWM, audio back to the firmware */
        fflush(stdout);
        if (res.err != 0) {
            printf("=== run #%lu: FAILED (%d): %s ===\n", (unsigned long)req.run_id, res.err,
                   res.error);
        } else {
            printf("=== run #%lu: exit %d, %lld ms, heap used %u B, leak %d B ===\n",
                   (unsigned long)req.run_id, res.exit_code, (long long)(res.run_us / 1000),
                   (unsigned)(res.heap_before - res.heap_loaded),
                   (int)res.heap_before - (int)res.heap_after);
        }
        fflush(stdout);
        pf_power_wake();            /* the app may have used GPIO38 (backlight) itself */

        if (tee) {
            stdout = console;
            fclose(tee);
        }
        portENTER_CRITICAL(&s_mux);
        s_status.last = res;
        s_status.has_last = true;
        s_status.done_id = req.run_id;
        s_status.state = PF_RUN_IDLE;
        portEXIT_CRITICAL(&s_mux);
    }
    return NULL;                    /* detached: the thread and its stack are freed */
}

esp_err_t pf_runner_start(void)
{
    return ESP_OK;                  /* the thread starts with each app (submit) */
}
