#pragma once

#include <arch/arm64/mmu.h>
#include <common/types.h>
#include <mm/buddy.h>
#include <mm/kmalloc.h>

struct mm_stats {
    u64 total_pages;
    u64 free_pages;
    u64 used_pages;
    u64 slab_bytes;
};

void mm_init(void);
void *alloc_pages(unsigned int order);
void free_pages(void *addr, unsigned int order);
void mm_get_stats(struct mm_stats *stats);

extern void *memcpy(void *dst, const void *src, size_t size);
extern void *memset(void *dst, int ch, size_t size);
extern void *memmove(void *dst, const void *src, size_t size);
