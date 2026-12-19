/* Stop test: run an app in real time and ask it to stop after N seconds.
 * Usage: stoptest app.wasm SECONDS */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "pf_wasm.h"

static int64_t mono_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000LL + t.tv_nsec / 1000; }
const char *esp_err_to_name(esp_err_t e) { return "ERR"; }
esp_err_t gpio_config(const gpio_config_t *c) { return 0; }
esp_err_t gpio_set_level(gpio_num_t g, uint32_t l) { return 0; }
int gpio_get_level(gpio_num_t g) { return 0; }
void vTaskDelay(TickType_t t) { usleep(t * 1000); }
TickType_t xTaskGetTickCount(void) { return mono_us() / 1000; }
int64_t esp_timer_get_time(void) { return mono_us(); }
size_t heap_caps_get_free_size(unsigned c) { return 300000; }
uint32_t sim_reg_read(uint32_t a) { return 0; }
void sim_reg_write(uint32_t a, uint32_t v) {}
void esp_fill_random(void *b, size_t n) { memset(b, 0x5a, n); }

static int64_t t_stop;
static void *stopper(void *a)
{
    sleep(*(int *)a);
    printf("== request stop\n");
    t_stop = mono_us();
    pf_wasm_request_stop();
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: stoptest app.wasm seconds\n"); return 2; }
    pf_wasm_init();
    int s = atoi(argv[2]);
    pthread_t t;
    pthread_create(&t, NULL, stopper, &s);
    pf_run_result_t r;
    char *av[] = {argv[1]};
    pf_wasm_run(argv[1], 1, av, &r);
    printf("RESULT err=%d exit=%d error='%s' stopped in %lld ms\n", r.err, r.exit_code, r.error,
           (long long)((mono_us() - t_stop) / 1000));
    return r.err == 0 ? 1 : 0;
}
