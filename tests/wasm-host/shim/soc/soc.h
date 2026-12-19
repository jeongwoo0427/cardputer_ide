#pragma once
#include <stdint.h>
uint32_t sim_reg_read(uint32_t); void sim_reg_write(uint32_t, uint32_t);
#define REG_READ(a) sim_reg_read(a)
#define REG_WRITE(a, v) sim_reg_write(a, v)
