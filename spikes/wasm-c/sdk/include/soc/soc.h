#pragma once
#include <stdint.h>
/* Registers live outside the app sandbox: the platform performs the access
 * (and checks the address is a peripheral register). Same names as ESP-IDF. */
uint32_t cide_reg_read(uint32_t addr);
void cide_reg_write(uint32_t addr, uint32_t val);
#define REG_READ(r)        cide_reg_read((uint32_t)(r))
#define REG_WRITE(r, v)    cide_reg_write((uint32_t)(r), (uint32_t)(v))
#define REG_SET_BIT(r, b)  REG_WRITE((r), REG_READ(r) | (b))
#define REG_CLR_BIT(r, b)  REG_WRITE((r), REG_READ(r) & ~(b))
#define BIT(n) (1UL << (n))
#define GPIO_OUT_W1TS_REG 0x60004008
#define GPIO_OUT1_W1TS_REG 0x60004014
