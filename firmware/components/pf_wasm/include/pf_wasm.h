#pragma once

#include "pf_loader.h"   /* pf_run_result_t */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * WebAssembly app runtime (WAMR, fast interpreter).
 *
 * C apps are compiled to WebAssembly in the browser (xcc). They call the same
 * function names as ESP-IDF (gpio_set_level, vTaskDelay, REG_WRITE, ...);
 * this component implements those imports on top of the real ESP-IDF
 * drivers, plus the few WASI calls the C library needs (printf, argv, exit).
 *
 * A misbehaving app traps (out-of-bounds access, bad register address,
 * failed ESP_ERROR_CHECK) instead of crashing the platform.
 */
void pf_wasm_init(void);

/** Ask the running app to stop (it ends at its next platform call). */
void pf_wasm_request_stop(void);

/** Load and run a .wasm app in the calling task. Blocking. */
void pf_wasm_run(const char *path, int argc, char *argv[], pf_run_result_t *res);

#ifdef __cplusplus
}
#endif
