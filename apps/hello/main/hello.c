/*
 * P1 test app: proves that an ELF loaded from the SD card can
 *   1. print through the platform's console (libc symbols),
 *   2. call FreeRTOS / ESP-IDF functions the platform exports,
 *   3. touch real hardware: it blinks the LCD backlight (G38).
 */
#include <stdio.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_system.h"

#define BACKLIGHT_GPIO 38

int main(int argc, char *argv[])
{
    printf("hello from an ELF app! argc=%d\n", argc);
    for (int i = 0; i < argc; i++) {
        printf("  argv[%d] = %s\n", i, argv[i]);
    }
    printf("free heap seen from inside the app: %lu bytes\n",
           (unsigned long)esp_get_free_heap_size());

    /* The platform already configured G38 as an output for the LCD. */
    for (int i = 0; i < 3; i++) {
        gpio_set_level(BACKLIGHT_GPIO, 0);
        vTaskDelay(pdMS_TO_TICKS(250));
        gpio_set_level(BACKLIGHT_GPIO, 1);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    printf("blinked the backlight 3 times, bye\n");
    return 42;
}
