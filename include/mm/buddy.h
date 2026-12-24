#pragma once

#include <common/list.h>
#include <common/lock.h>
#include <common/types.h>

#define BUDDY_PAGE_SIZE 0x1000UL
#define BUDDY_PAGE_SHIFT 12U
#define BUDDY_MAX_ORDER 12U
#define BUDDY_MAX_BLOCK_SIZE (1UL << ((BUDDY_MAX_ORDER - 1) + BUDDY_PAGE_SHIFT))

#define PAGE_FLAG_FREE (1U << 0)

struct page {
    struct list_head list;
    void *slab;
    unsigned int order;
    unsigned int flags;
};

struct free_list {
    struct list_head free_list;
    unsigned long nr_free_blocks;
};

struct phys_mem_pool {
    paddr_t start;
    size_t size;
    unsigned long nr_pages;
    struct page *pages;
    struct spin_lock lock;
    struct free_list free_lists[BUDDY_MAX_ORDER];
    unsigned long free_pages;
};

extern struct phys_mem_pool global_mem_pool;

int buddy_init(struct phys_mem_pool *pool, paddr_t start, size_t size,
               struct page *metadata);
struct page *buddy_alloc_pages(struct phys_mem_pool *pool, unsigned int order);
void buddy_free_pages(struct phys_mem_pool *pool, struct page *page);
struct page *page_from_paddr(struct phys_mem_pool *pool, paddr_t paddr);
struct page *page_from_virt(struct phys_mem_pool *pool, const void *ptr);
paddr_t page_to_paddr(struct phys_mem_pool *pool, const struct page *page);
void *page_to_virt(struct phys_mem_pool *pool, const struct page *page);
unsigned long buddy_free_page_count(const struct phys_mem_pool *pool);
