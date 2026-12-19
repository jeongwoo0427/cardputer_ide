#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int      err;           /* 0 = loaded and ran; <0 = load failed (negative errno) */
    int      exit_code;     /* value returned from the app's main() */
    size_t   file_size;     /* ELF file size in bytes */
    int64_t  load_us;       /* time to relocate */
    int64_t  run_us;        /* time spent inside main() */
    size_t   heap_before;   /* free internal heap before loading */
    size_t   heap_loaded;   /* free internal heap while the app is loaded */
    size_t   heap_after;    /* free internal heap after unloading */
    char     error[96];     /* why it failed or trapped ("" if fine) */
} pf_run_result_t;

/** Register the platform's symbol table. Call once at boot. */
void pf_loader_init(void);

/**
 * Load an ELF app from the filesystem, run its main() in the calling task,
 * then unload it. Blocking.
 */
void pf_loader_run(const char *path, int argc, char *argv[], pf_run_result_t *res);

#ifdef __cplusplus
}
#endif
