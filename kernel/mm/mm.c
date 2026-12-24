#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <mm/buddy.h>
#include <mm/mm.h>
#include <mm/slab.h>
#include <platform/raspi3.h>

extern char __image_end[];

struct phys_mem_pool global_mem_pool;

void mm_init(void)
{
    paddr_t free_start = ROUND_UP(virt_to_phys(__image_end), PAGE_SIZE);
    paddr_t usable_end = RASPI3_USABLE_RAM_END;
    u64 available;
    u64 max_pages;
    u64 metadata_size;
    paddr_t pool_start;
    size_t pool_size;
    struct page *metadata;

    if (free_start >= usable_end) {
        panic("image end 0x%lx leaves no usable RAM", free_start);
    }

    available = usable_end - free_start;
    max_pages = available / (PAGE_SIZE + sizeof(struct page));
    metadata_size = ROUND_UP(max_pages * sizeof(struct page), PAGE_SIZE);
    pool_start = ROUND_UP(free_start + metadata_size, BUDDY_MAX_BLOCK_SIZE);
    if (pool_start >= usable_end) {
        panic("unable to reserve page metadata and aligned pool");
    }
    pool_size = (usable_end - pool_start) & PAGE_MASK;
    metadata = (struct page *)phys_to_virt(free_start);

    if (buddy_init(&global_mem_pool, pool_start, pool_size, metadata) != 0) {
        panic("buddy allocator initialization failed");
    }
    slab_init();

    kinfo("mm: image ends at 0x%lx, metadata at 0x%lx (%lu KiB)\n",
          (u64)free_start, free_start, metadata_size >> 10);
    kinfo("mm: page pool [0x%lx, 0x%lx), %lu pages, %lu free (%lu MiB)\n",
          (paddr_t)global_mem_pool.start,
          (paddr_t)(global_mem_pool.start + global_mem_pool.size),
          (u64)global_mem_pool.nr_pages,
          (u64)global_mem_pool.free_pages,
          ((u64)global_mem_pool.free_pages << PAGE_SHIFT) >> 20);
}

void *alloc_pages(unsigned int order)
{
    struct page *page = buddy_alloc_pages(&global_mem_pool, order);

    if (page == NULL) {
        return NULL;
    }
    return page_to_virt(&global_mem_pool, page);
}

void free_pages(void *addr, unsigned int order)
{
    struct page *page;

    if (addr == NULL) {
        return;
    }
    if (!is_direct_map_address(addr)) {
        BUG("free_pages expects a direct-map address, got %p", addr);
    }
    page = page_from_virt(&global_mem_pool, addr);
    if (page == NULL) {
        BUG("free_pages address outside pool: %p", addr);
    }
    BUG_ON(page->order != order);
    buddy_free_pages(&global_mem_pool, page);
}

void mm_get_stats(struct mm_stats *stats)
{
    u64 total = global_mem_pool.nr_pages;
    u64 free = buddy_free_page_count(&global_mem_pool);

    stats->total_pages = total;
    stats->free_pages = free;
    stats->used_pages = total - free;
    stats->slab_bytes = 0;
}
