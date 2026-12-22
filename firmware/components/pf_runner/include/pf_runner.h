#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
#include "pf_loader.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PF_APP_DIR       "/sdcard/CardputerIDE/apps"
/* Run from the IDE without installing: one build at a time, overwritten by the next */
#define PF_RUN_DIR       "/sdcard/CardputerIDE/.run"
#define PF_APP_NAME_MAX  32

typedef enum {
    PF_RUN_IDLE = 0,
    PF_RUN_RUNNING,
} pf_run_state_t;

typedef struct {
    pf_run_state_t  state;
    char            app[PF_APP_NAME_MAX + 1];  /* running app, or last one */
    uint32_t        run_id;                    /* increments on every submit */
    uint32_t        done_id;                   /* run_id of the last finished run */
    bool            has_last;
    pf_run_result_t last;                      /* result of run done_id */
} pf_runner_status_t;

/** Start the app runner task. Apps run there, one at a time. */
esp_err_t pf_runner_start(void);

/**
 * Queue an app run.
 * @param app   name without extension; file is PF_APP_DIR/<app>.elf
 * @param args  space separated arguments (may be NULL)
 * @param run_id  out: id of this run
 * @return ESP_ERR_INVALID_STATE if an app is already running,
 *         ESP_ERR_INVALID_ARG for a bad name
 */
esp_err_t pf_runner_submit(const char *app, const char *args, uint32_t *run_id);

void pf_runner_get_status(pf_runner_status_t *out);

/** Ask the running app to stop. If it is still running a few seconds later,
 *  the caller should restart the platform (ELF apps, or a loop with no calls). */
void pf_runner_request_stop(void);

typedef enum { PF_APP_NONE = 0, PF_APP_WASM, PF_APP_ELF, PF_APP_PY } pf_app_kind_t;

/** Locate app @p name on the SD card (.wasm, then .py, then .elf). */
pf_app_kind_t pf_app_find(const char *name, char *path, size_t len);
/** Same, in another folder (PF_RUN_DIR). */
pf_app_kind_t pf_app_find_in(const char *dir, const char *name, char *path, size_t len);
/** pf_runner_submit for a build in PF_RUN_DIR (the IDE's Run) instead of PF_APP_DIR. */
esp_err_t pf_runner_submit_scratch(const char *app, const char *args, uint32_t *run_id);

/** The Python REPL in the runner (status.app is PF_REPL_APP); lines: pf_python_repl_input(). */
#define PF_REPL_APP "python-repl"
esp_err_t pf_runner_submit_repl(uint32_t *run_id);

/** true if @p name is 1..32 chars of [A-Za-z0-9_-] */
bool pf_app_name_valid(const char *name);

#ifdef __cplusplus
}
#endif
