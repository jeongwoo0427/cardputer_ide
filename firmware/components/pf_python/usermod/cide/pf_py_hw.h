/*
 * Hardware calls for the Python modules. Plain C types only: modcide.c is
 * also preprocessed on the build host (MicroPython's qstr scan), where
 * ESP-IDF headers do not exist.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

int      pf_py_gpio_config(int pin, int mode, bool pull_up, bool pull_down);  /* esp_err_t */
int      pf_py_gpio_set_level(int pin, int level);
int      pf_py_gpio_get_level(int pin);
bool     pf_py_gpio_forbidden(int pin);
bool     pf_py_reg_allowed(uint32_t addr);
uint32_t pf_py_reg_read(uint32_t addr);
void     pf_py_reg_write(uint32_t addr, uint32_t val);
void     pf_py_delay_ms(uint32_t ms);
uint64_t pf_py_time_us(void);
const char *pf_py_err_name(int err);
