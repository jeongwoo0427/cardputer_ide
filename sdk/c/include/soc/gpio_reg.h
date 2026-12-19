/* ESP32-S3 GPIO registers (TRM chapter "IO MUX and GPIO Matrix") */
#pragma once
#define DR_REG_GPIO_BASE      0x60004000
#define GPIO_OUT_REG          (DR_REG_GPIO_BASE + 0x0004)  /* GPIO0-31 output value */
#define GPIO_OUT_W1TS_REG     (DR_REG_GPIO_BASE + 0x0008)  /* write 1 to set */
#define GPIO_OUT_W1TC_REG     (DR_REG_GPIO_BASE + 0x000C)  /* write 1 to clear */
#define GPIO_OUT1_REG         (DR_REG_GPIO_BASE + 0x0010)  /* GPIO32-48 output value */
#define GPIO_OUT1_W1TS_REG    (DR_REG_GPIO_BASE + 0x0014)
#define GPIO_OUT1_W1TC_REG    (DR_REG_GPIO_BASE + 0x0018)
#define GPIO_ENABLE_REG       (DR_REG_GPIO_BASE + 0x0020)
#define GPIO_ENABLE1_REG      (DR_REG_GPIO_BASE + 0x002C)
#define GPIO_IN_REG           (DR_REG_GPIO_BASE + 0x003C)
#define GPIO_IN1_REG          (DR_REG_GPIO_BASE + 0x0040)
