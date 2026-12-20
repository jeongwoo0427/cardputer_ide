/*
 * New cide app.
 *
 * Runs inside the platform's app runner task. printf output streams to your
 * computer (`cide run`). Return from main() to finish; the return value is shown
 * as the exit code.
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

int main(int argc, char *argv[])
{
    printf("hello from %s\n", argv[0]);

    for (int i = 1; i <= 3; i++) {
        printf("tick %d\n", i);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return 0;
}
