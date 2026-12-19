/*
 * P3 boot self-test (C compiled to WebAssembly).
 * Checks: printf/argv, ESP-IDF-style GPIO calls, register access through
 * REG_READ/REG_WRITE, timing, and plain C (structs, bit ops, CRC).
 * Visible result: the LCD backlight blinks 3 times.
 */
#include <stdio.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "soc/soc.h"
#include "soc/gpio_reg.h"

#define BACKLIGHT_GPIO 38

typedef struct {
    const char *name;
    int passed;
} check_t;

static uint16_t crc16_modbus(const uint8_t *p, int len)
{
    uint16_t crc = 0xFFFF;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) {
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
        }
    }
    return crc;
}

int main(int argc, char *argv[])
{
    check_t checks[4];
    int n = 0;

    printf("selftest: hello from WebAssembly, argc=%d argv[0]=%s\n", argc, argv[0]);

    /* 1. GPIO through the ESP-IDF API: blink the backlight */
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < 3; i++) {
        gpio_set_level(BACKLIGHT_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(200));
        gpio_set_level(BACKLIGHT_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    int64_t dt_ms = (esp_timer_get_time() - t0) / 1000;
    checks[n].name = "blink timing ~1200ms";
    checks[n++].passed = dt_ms >= 1150 && dt_ms <= 1400;
    printf("  blink took %d ms\n", (int)dt_ms);

    /* 2. Register level: G38 is bit 6 of the second output bank */
    uint32_t bit = BIT(BACKLIGHT_GPIO - 32);
    REG_WRITE(GPIO_OUT1_W1TC_REG, bit);                 /* backlight off */
    int off_ok = (REG_READ(GPIO_OUT1_REG) & bit) == 0;
    vTaskDelay(pdMS_TO_TICKS(300));
    REG_WRITE(GPIO_OUT1_W1TS_REG, bit);                 /* backlight on */
    int on_ok = (REG_READ(GPIO_OUT1_REG) & bit) != 0;
    checks[n].name = "REG_WRITE/REG_READ GPIO_OUT1";
    checks[n++].passed = off_ok && on_ok;
    printf("  GPIO_OUT1_REG = 0x%08x\n", (unsigned)REG_READ(GPIO_OUT1_REG));

    /* 3. Plain C */
    const uint8_t frame[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0A};
    uint16_t crc = crc16_modbus(frame, sizeof(frame));
    checks[n].name = "modbus crc16";
    checks[n++].passed = crc == 0xCDC5;

    /* 4. Error path returns ESP-IDF codes */
    checks[n].name = "gpio_set_level rejects flash pin";
    checks[n++].passed = gpio_set_level(27, 1) == ESP_ERR_INVALID_ARG;

    int failed = 0;
    for (int i = 0; i < n; i++) {
        printf("  [%s] %s\n", checks[i].passed ? "PASS" : "FAIL", checks[i].name);
        failed += !checks[i].passed;
    }
    printf("selftest: %d/%d passed\n", n - failed, n);
    return failed;   /* exit code 0 = all good */
}
