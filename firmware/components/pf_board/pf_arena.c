/*
 * App arena: one big block taken at boot, before Wi-Fi, TLS and the web server
 * break the heap into pieces. A WebAssembly app's linear memory (64 KB pages)
 * and the MicroPython GC heap need one contiguous block; after boot ~128 KB is
 * free but the largest piece can be under 50 KB (seen on device, 0.9.15).
 * Only one app runs at a time, so one block is enough.
 */
#include <stdatomic.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "pf_board.h"

static const char *TAG = "pf_arena";
static uint8_t *s_arena;
static atomic_bool s_busy;

void pf_arena_init(void)
{
    if (!s_arena) {
        s_arena = heap_caps_aligned_alloc(16, PF_ARENA_SIZE, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        ESP_LOGI(TAG, "%u KB app block %s", PF_ARENA_SIZE / 1024, s_arena ? "reserved" : "NOT reserved");
    }
}

void *pf_arena_take(size_t size)
{
    bool expect = false;
    if (!s_arena || size > PF_ARENA_SIZE || !atomic_compare_exchange_strong(&s_busy, &expect, true)) {
        return NULL;
    }
    return s_arena;
}

bool pf_arena_owns(const void *p)
{
    return s_arena && (const uint8_t *)p >= s_arena && (const uint8_t *)p < s_arena + PF_ARENA_SIZE;
}

bool pf_arena_available(size_t size)
{
    return s_arena && size <= PF_ARENA_SIZE && !atomic_load(&s_busy);
}

void pf_arena_give(void *p)
{
    if (pf_arena_owns(p)) {
        atomic_store(&s_busy, false);
    }
}
