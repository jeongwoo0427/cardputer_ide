/*
 * Tutorial 01 - Hello, Cardputer (C)
 *
 * What you learn
 *   - where a C app starts (main) and how it ends (return)
 *   - printing with printf and with ESP-IDF's logging macros (ESP_LOGI)
 *   - waiting with FreeRTOS: vTaskDelay(pdMS_TO_TICKS(ms))
 *   - measuring time with esp_timer_get_time()
 *
 * Run it with the Run button (or Ctrl/Cmd+Enter). The text appears in the IDE's
 * Output panel (and on the Cardputer's screen when you start the app there).
 * Esc on the Cardputer, holding G0 for a second, or the IDE's Stop button stops an app.
 *
 * Same lesson in Python: tutorials/01_hello_py
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"

/* Every log line carries a tag: the name of the part of the program that wrote it. */
static const char *TAG = "hello";

int main(void)
{
    printf("Hello, Cardputer!\n");

    /* esp_timer_get_time(): microseconds since the Cardputer started */
    int64_t start = esp_timer_get_time();

    for (int i = 1; i <= 5; i++) {
        /* ESP_LOGI = log at "info" level: "I (time) hello: tick 1 of 5" */
        ESP_LOGI(TAG, "tick %d of 5", i);

        /* Sleep for 500 ms. FreeRTOS counts time in ticks; pdMS_TO_TICKS converts
         * milliseconds to ticks (here 1 tick = 1 ms). While this app sleeps, the
         * rest of the system (Wi-Fi, the screen, ...) keeps running. */
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    int64_t took_ms = (esp_timer_get_time() - start) / 1000;
    ESP_LOGI(TAG, "done in %lld ms", took_ms);

    /* Other log levels: ESP_LOGW (warning) and ESP_LOGE (error) */
    ESP_LOGW(TAG, "this is what a warning looks like");

    return 0;   /* the exit code the IDE shows: 0 = success */
}
