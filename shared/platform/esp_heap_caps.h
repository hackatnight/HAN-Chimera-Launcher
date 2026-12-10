/* Builds outside ESP-IDF (P4 .papp apps): heap_caps_* on the launcher's allocator.
 * MALLOC_CAP_INTERNAL = internal SRAM (PAPP_MEM_FAST), falling back to PSRAM; libc free() frees either. */
#pragma once
#include <string.h>
#include "papp/papp.h"
#define MALLOC_CAP_EXEC     (1u << 0)
#define MALLOC_CAP_32BIT    (1u << 1)
#define MALLOC_CAP_8BIT     (1u << 2)
#define MALLOC_CAP_DMA      (1u << 3)
#define MALLOC_CAP_SPIRAM   (1u << 10)
#define MALLOC_CAP_INTERNAL (1u << 11)
static inline void *heap_caps_malloc(size_t n, unsigned caps)
{
    void *p = NULL;
#ifndef ESP_HEAP_NO_FAST
    if (caps & MALLOC_CAP_INTERNAL) p = papp_alloc(n, PAPP_MEM_FAST, 4);
#endif
    return p ? p : papp_alloc(n, PAPP_MEM_ANY, 4);
}
static inline void *heap_caps_calloc(size_t k, size_t n, unsigned caps)
{
    void *p = heap_caps_malloc(k * n, caps);
    if (p) memset(p, 0, k * n);
    return p;
}
static inline void heap_caps_free(void *p) { papp_free(p); }
static inline void *heap_caps_aligned_alloc(size_t align, size_t n, unsigned caps)
{
    void *p = NULL;
#ifndef ESP_HEAP_NO_FAST
    if (caps & MALLOC_CAP_INTERNAL) p = papp_alloc(n, PAPP_MEM_FAST, align);
#endif
    return p ? p : papp_alloc(n, (caps & MALLOC_CAP_DMA) ? PAPP_MEM_DMA : PAPP_MEM_ANY, align);
}
/* free bytes: internal SRAM for MALLOC_CAP_INTERNAL, else PSRAM; the largest block is not known: the free total */
static inline size_t heap_caps_get_free_size(unsigned caps)
{
    return papp_mem_free_size((caps & MALLOC_CAP_INTERNAL) ? PAPP_MEM_FAST : PAPP_MEM_LARGE);
}
static inline size_t heap_caps_get_largest_free_block(unsigned caps) { return heap_caps_get_free_size(caps); }
