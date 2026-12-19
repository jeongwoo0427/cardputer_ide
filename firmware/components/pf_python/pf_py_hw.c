/* Hardware side of the Python modules (see usermod/cide/modcide.c). Same
 * protections as the WebAssembly API in pf_wasm.c. */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "soc/soc.h"
#include "pf_crumb.h"
#include "pf_py_hw.h"

bool pf_py_gpio_forbidden(int gpio)
{
    /* flash/PSRAM bus and USB: touching them kills the device or the link */
    return (gpio >= 26 && gpio <= 32) || gpio == 19 || gpio == 20 || gpio < 0 || gpio > 48;
}

int pf_py_gpio_config(int pin, int mode, bool pull_up, bool pull_down)
{
    pf_crumb_set("py:gpio.config");
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << pin,
        .mode = (gpio_mode_t)mode,
        .pull_up_en = pull_up ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = pull_down ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&cfg);
}

int pf_py_gpio_set_level(int pin, int level)
{
    return gpio_set_level((gpio_num_t)pin, level);
}

int pf_py_gpio_get_level(int pin)
{
    return gpio_get_level((gpio_num_t)pin);
}

bool pf_py_reg_allowed(uint32_t addr)
{
    return (addr & 3) == 0 && addr >= 0x60000000u && addr < 0x600D1000u;
}

uint32_t pf_py_reg_read(uint32_t addr)
{
    return REG_READ(addr);
}

void pf_py_reg_write(uint32_t addr, uint32_t val)
{
    REG_WRITE(addr, val);
}

void pf_py_delay_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1);
}

uint64_t pf_py_time_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

const char *pf_py_err_name(int err)
{
    return esp_err_to_name(err);
}
