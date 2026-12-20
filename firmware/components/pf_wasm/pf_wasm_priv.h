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
