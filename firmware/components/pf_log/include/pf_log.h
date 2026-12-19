#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Platform log capture.
 *
 * Everything printed by ESP_LOGx (any task) and by printf/puts inside an app
 * run is copied into a RAM ring buffer, so the Mac can read it over Wi-Fi
 * (GET /log). Output still goes to the USB console as before.
 *
 * Offsets are byte counts since boot and only grow; a reader keeps the last
 * offset it saw and asks for everything after it.
 */
void pf_log_init(void);

/** Append raw bytes to the ring. */
void pf_log_write(const char *data, size_t len);

/**
 * Copy bytes written after @p since into @p out.
 * If @p since is older than the ring (overwritten) or newer than now
 * (reader from a previous boot), reading restarts at the oldest byte kept.
 *
 * @return bytes copied; *next is the offset to pass next time
 */
size_t pf_log_read(uint32_t since, char *out, size_t max, uint32_t *next);

/** Current end offset (a reader starting here sees only new output). */
uint32_t pf_log_end(void);

/**
 * Create a FILE that writes to both @p console and the ring.
 * Assign it to `stdout` inside a task to capture that task's printf.
 */
FILE *pf_log_tee_open(FILE *console);

#ifdef __cplusplus
}
#endif
