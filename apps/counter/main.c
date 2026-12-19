/*
 * counter: prints a number every half second and never exits.
 * Use it to try the stop key (Esc or G0) on the device.
 * The second half spins without vTaskDelay, so the platform has to
 * interrupt plain wasm code too.
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"

int main(void)
{
    for (int i = 1; i <= 10; i++) {
        printf("tick %d\n", i);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    printf("now busy-looping (no delay)...\n");
    volatile unsigned n = 0;
    int64_t last = esp_timer_get_time();
    while (1) {
        n++;
        int64_t now = esp_timer_get_time();
        if (now - last > 1000000) {
            printf("spin %u\n", n);
            last = now;
        }
    }
}
