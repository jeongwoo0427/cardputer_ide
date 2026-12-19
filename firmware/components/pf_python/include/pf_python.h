#pragma once

#include "pf_loader.h"   /* pf_run_result_t */

#ifdef __cplusplus
extern "C" {
#endif

/** Run a Python app (source file) in the calling task. Blocking. */
void pf_python_run(const char *path, int argc, char *argv[], pf_run_result_t *res);

/** Raise KeyboardInterrupt in the running app (safe from any task). */
void pf_python_request_stop(void);

#ifdef __cplusplus
}
#endif
