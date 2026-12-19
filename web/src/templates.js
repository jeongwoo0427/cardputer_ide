export const TEMPLATES = {
  hello: `#include <stdio.h>
#include "freertos/task.h"

int main(int argc, char *argv[])
{
    printf("hello from %s\\n", argv[0]);
    for (int i = 1; i <= 5; i++) {
        printf("tick %d\\n", i);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return 0;
}
`,
  blink: `/* Blink the LCD backlight (GPIO 38) with the ESP-IDF GPIO driver. */
#include <stdio.h>
#include "driver/gpio.h"
#include "freertos/task.h"

#define BACKLIGHT_GPIO 38

int main(void)
{
    gpio_config_t io = {
        .pin_bit_mask = BIT64(BACKLIGHT_GPIO),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&io);

    for (int i = 0; i < 6; i++) {
        gpio_set_level(BACKLIGHT_GPIO, i % 2);
        printf("backlight %s\\n", i % 2 ? "on" : "off");
        vTaskDelay(pdMS_TO_TICKS(400));
    }
    gpio_set_level(BACKLIGHT_GPIO, 1);
    return 0;
}
`,
  empty: `#include <stdio.h>

int main(void)
{
    return 0;
}
`,
};
