/* Host shim: the reserved app block (pf_arena) on top of malloc. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#define PF_ARENA_SIZE (72 * 1024)
void pf_arena_init(void);
void *pf_arena_take(size_t size);
bool pf_arena_owns(const void *p);
bool pf_arena_available(size_t size);
void pf_arena_give(void *p);
