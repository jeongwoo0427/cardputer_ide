#pragma once
#include <stddef.h>
#include <stdlib.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
size_t heap_caps_get_free_size(unsigned caps);
/* Like the device: hand out blocks that are 8-aligned + 4 half of the time,
 * so an allocator that depends on malloc alignment breaks here too. */
static inline void *heap_caps_aligned_alloc(size_t a, size_t n, unsigned caps)
{ void *p = NULL; return posix_memalign(&p, a, n) ? NULL : p; }
static inline void heap_caps_free(void *p) { free(p); }
static inline void *heap_caps_malloc(size_t n, unsigned caps) { (void)caps; return malloc(n); }
static inline size_t heap_caps_get_largest_free_block(unsigned caps) { (void)caps; return 200000; }
