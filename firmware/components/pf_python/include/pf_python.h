#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "pf_loader.h"   /* pf_run_result_t */

#ifdef __cplusplus
extern "C" {
#endif

/** Run a Python app (source file) in the calling task. Blocking. */
void pf_python_run(const char *path, int argc, char *argv[], pf_run_result_t *res);

/** Interactive Python in the calling task until pf_python_request_stop(). Lines come from
 *  pf_python_repl_input(); the transcript goes to stdout. Blocking. */
void pf_python_repl(pf_run_result_t *res);
/** Give the REPL one line (no newline needed). false: no REPL, or its input is full. */
bool pf_python_repl_input(const char *line);
/** Ctrl+C: interrupt the running statement, or drop the one being typed. */
void pf_python_repl_interrupt(void);
bool pf_python_repl_active(void);
/** true while the REPL waits at its prompt (not running code). */
bool pf_python_repl_idle(void);
/** true once after a statement that drew on the screen (the terminal leaves the drawing up). */
bool pf_python_repl_take_drew(void);
/** Tab completion for @p text (the input up to the cursor). out: the text to insert, a '\n',
 *  then the candidates (space separated) when there are several. false: busy / no REPL. */
bool pf_python_repl_complete(const char *text, char *out, size_t out_len);

/** Raise KeyboardInterrupt in the running app (safe from any task). */
void pf_python_request_stop(void);

#ifdef __cplusplus
}
#endif
