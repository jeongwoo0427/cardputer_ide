#pragma once
/* Shared between pf_wasm.c and pf_wasm_dev.c. */
#include <stdbool.h>
#include <stdint.h>
#include "wasm_export.h"

void *pf_wasm_app_ptr(wasm_exec_env_t env, uint32_t off, uint32_t size);
void pf_wasm_trap(wasm_exec_env_t env, const char *msg);
bool pf_wasm_stopping(void);
/** Register the device API imports (esp_lcd, ledc, esp_adc, i2c_master, esp_codec_dev, bsp_*). */
void pf_wasm_dev_register(void);

/* WASI file access on /sdcard (pf_wasm_fs.c); fds 4 and up are files, 3 is the preopened "/" */
void pf_wasm_fs_register(void);
/* esp_http_client_* (pf_wasm_net.c) */
void pf_wasm_net_register(void);
/* led_strip_* and ir_* (pf_wasm_parts.c) */
void pf_wasm_parts_register(void);
void pf_wasm_fs_reset(void);                  /* close what the app left open */
bool pf_wasm_fs_is_file(int32_t fd);
int32_t pf_wasm_fs_read(wasm_exec_env_t env, int32_t fd, uint32_t iovs, uint32_t n, uint32_t *nread);
int32_t pf_wasm_fs_write(wasm_exec_env_t env, int32_t fd, uint32_t iovs, uint32_t n, uint32_t *nwritten);
int32_t pf_wasm_fs_seek(wasm_exec_env_t env, int32_t fd, int64_t off, int32_t whence, uint32_t newoff_off);
int32_t pf_wasm_fs_close(int32_t fd);
int32_t pf_wasm_fs_filestat(wasm_exec_env_t env, int32_t fd, uint8_t *buf);
int32_t pf_wasm_fs_prestat_get(wasm_exec_env_t env, int32_t fd, uint32_t buf_off);
