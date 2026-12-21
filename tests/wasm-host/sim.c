/* Simulated ESP-IDF for running the real pf_wasm.c on a PC. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "pf_wasm.h"
#include "pf_board.h"
/* pf_arena: one 72 KB block, as on the device */
static unsigned char *s_arena; static bool s_arena_used;
void pf_arena_init(void) { if (!s_arena) s_arena = malloc(PF_ARENA_SIZE); }
void *pf_arena_take(size_t size) { if (!s_arena || s_arena_used || size > PF_ARENA_SIZE) return NULL; s_arena_used = true; return s_arena; }
bool pf_arena_owns(const void *p) { return s_arena && p == s_arena; }
bool pf_arena_available(size_t size) { return s_arena && !s_arena_used && size <= PF_ARENA_SIZE; }
void pf_arena_give(void *p) { if (p == s_arena) s_arena_used = false; }
void pf_wasm_dev_register(void) {}                 /* device natives: not simulated here */
static int64_t now_us; static uint32_t out1;
const char *esp_err_to_name(esp_err_t e) { return e == 0x102 ? "ESP_ERR_INVALID_ARG" : "ERR"; }
esp_err_t gpio_config(const gpio_config_t *c) { printf("  [hw] gpio_config mask=0x%llx mode=%d\n", (unsigned long long)c->pin_bit_mask, c->mode); return 0; }
esp_err_t gpio_set_level(gpio_num_t g, uint32_t l) { if (g == 38) out1 = l ? (out1 | 0x40) : (out1 & ~0x40u); printf("  [hw] G%d=%u\n", g, l); return 0; }
int gpio_get_level(gpio_num_t g) { return 0; }
void vTaskDelay(TickType_t t) { now_us += (int64_t)t * 1000; }
TickType_t xTaskGetTickCount(void) { return now_us / 1000; }
int64_t esp_timer_get_time(void) { return now_us; }
size_t heap_caps_get_free_size(unsigned c) { return 300000; }
uint32_t sim_reg_read(uint32_t a) { return a == 0x60004010 ? out1 : 0; }
void sim_reg_write(uint32_t a, uint32_t v) { printf("  [hw] REG_WRITE 0x%08x = 0x%08x\n", a, v); if (a == 0x60004014) out1 |= v; if (a == 0x60004018) out1 &= ~v; }
void esp_fill_random(void *b, size_t n) { memset(b, 0x5a, n); }
int main(int argc, char **argv) {
    pf_wasm_init();
    for (int i = 1; i < argc; i++) {
        char *av[] = { "app", "boot", "test", NULL };
        pf_run_result_t r;
        pf_wasm_run(argv[i], 3, av, &r);
        printf("RESULT %s: err=%d exit=%d error='%s'\n\n", argv[i], r.err, r.exit_code, r.error);
    }
    return 0;
}
