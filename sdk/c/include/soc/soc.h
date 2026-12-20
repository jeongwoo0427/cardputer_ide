/* CardputerIDE SDK — register access with the same names as ESP-IDF soc/soc.h.
 *
 * In WebAssembly apps a pointer can't reach real hardware (the app lives in
 * a sandbox), so REG_READ/REG_WRITE ask the platform to do the access. Only
 * the peripheral register window (0x60000000-0x600D0FFF) is allowed.
 */
#pragma once
#include <stdint.h>

/** Read a peripheral register (what REG_READ calls). */
uint32_t cide_reg_read(uint32_t addr);
/** Write a peripheral register (what REG_WRITE calls). */
void     cide_reg_write(uint32_t addr, uint32_t val);

#ifndef BIT
#define BIT(n) (1UL << (n))
#endif
#define REG_READ(_r)              cide_reg_read((uint32_t)(_r))     /*!< read a 32-bit register */
#define REG_WRITE(_r, _v)         cide_reg_write((uint32_t)(_r), (uint32_t)(_v))   /*!< write a 32-bit register */
#define REG_SET_BIT(_r, _b)       REG_WRITE((_r), REG_READ(_r) | (_b))   /*!< set the bits in _b */
#define REG_CLR_BIT(_r, _b)       REG_WRITE((_r), REG_READ(_r) & ~(_b))  /*!< clear the bits in _b */
#define REG_GET_BIT(_r, _b)       (REG_READ(_r) & (_b))                  /*!< the bits of _b that are set */
#define REG_SET_FIELD(_r, _f, _v) REG_WRITE((_r), (REG_READ(_r) & ~((_f##_V) << (_f##_S))) | (((_v) & (_f##_V)) << (_f##_S)))
#define REG_GET_FIELD(_r, _f)     ((REG_READ(_r) >> (_f##_S)) & (_f##_V))
