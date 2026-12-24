#include <arch/arm64/mmu.h>
#include <common/atomic.h>
#include <common/kprintf.h>
#include <common/list.h>
#include <common/macro.h>
#include <mm/buddy.h>
#include <mm/mm.h>

static inline unsigned long page_offset(const struct phys_mem_pool *pool,
                                        const struct page *page)
{
    return (unsigned long)(page - pool->pages);
}

static void add_free_block(struct phys_mem_pool *pool, unsigned long pfn,
                           unsigned int order)
{
    struct page *page = &pool->pages[pfn];

    BUG_ON(pfn & ((1UL << order) - 1));
    BUG_ON(pfn + (1UL << order) > pool->nr_pages);
    BUG_ON(page->flags & PAGE_FLAG_FREE);

    page->order = order;
    page->flags |= PAGE_FLAG_FREE;
    page->slab = NULL;
    list_add_tail(&page->list, &pool->free_lists[order].free_list);
    pool->free_lists[order].nr_free_blocks++;
    pool->free_pages += 1UL << order;
}

int buddy_init(struct phys_mem_pool *pool, paddr_t start, size_t size,
               struct page *metadata)
{
    unsigned long nr_pages;
    unsigned long pfn = 0;

    if (pool == NULL || metadata == NULL || size < BUDDY_PAGE_SIZE) {
        return -1;
    }
    if (!IS_ALIGNED(start, BUDDY_PAGE_SIZE) ||
        !IS_ALIGNED(start, BUDDY_MAX_BLOCK_SIZE)) {
        return -1;
    }

    nr_pages = size >> BUDDY_PAGE_SHIFT;
    pool->start = start;
    pool->size = nr_pages << BUDDY_PAGE_SHIFT;
    pool->nr_pages = nr_pages;
    pool->pages = metadata;
    pool->free_pages = 0;
    spin_lock_init(&pool->lock);

    memset(metadata, 0, nr_pages * sizeof(struct page));
    for (unsigned int order = 0; order < BUDDY_MAX_ORDER; order++) {
        init_list_head(&pool->free_lists[order].free_list);
        pool->free_lists[order].nr_free_blocks = 0;
    }

    /*
     * Pool start is aligned to the largest block size, so blocks can be
     * inserted greedily from the highest order down while preserving the
     * buddy alignment invariant (pfn % 2^order == 0).
     */
    for (unsigned int order = BUDDY_MAX_ORDER; order-- > 0;) {
        unsigned long block_pages = 1UL << order;

        while ((pfn & (block_pages - 1)) == 0 &&
               pfn + block_pages <= nr_pages) {
            add_free_block(pool, pfn, order);
            pfn += block_pages;
        }
    }

    if (pfn != nr_pages) {
        return -1;
    }
    return 0;
}

struct page *buddy_alloc_pages(struct phys_mem_pool *pool, unsigned int order)
{
    struct page *page;
    unsigned int current_order;
    unsigned long pfn;
    u64 flags;

    if (pool == NULL || order >= BUDDY_MAX_ORDER) {
        return NULL;
    }

    flags = spin_lock_irqsave(&pool->lock);

    current_order = order;
    while (current_order < BUDDY_MAX_ORDER &&
           list_empty(&pool->free_lists[current_order].free_list)) {
        current_order++;
    }
    if (current_order == BUDDY_MAX_ORDER) {
        spin_unlock_irqrestore(&pool->lock, flags);
        return NULL;
    }

    page = list_first_entry(&pool->free_lists[current_order].free_list,
                            struct page, list);
    list_del_init(&page->list);
    pool->free_lists[current_order].nr_free_blocks--;
    pfn = page_offset(pool, page);

    while (current_order > order) {
        struct page *buddy;

        current_order--;
        buddy = &pool->pages[pfn + (1UL << current_order)];
        BUG_ON(buddy->flags & PAGE_FLAG_FREE);
        buddy->order = current_order;
        buddy->flags |= PAGE_FLAG_FREE;
        buddy->slab = NULL;
        list_add_tail(&buddy->list, &pool->free_lists[current_order].free_list);
        pool->free_lists[current_order].nr_free_blocks++;
    }

    page->order = order;
    page->flags &= ~PAGE_FLAG_FREE;
    page->slab = NULL;
    pool->free_pages -= 1UL << order;

    spin_unlock_irqrestore(&pool->lock, flags);
    return page;
}

void buddy_free_pages(struct phys_mem_pool *pool, struct page *page)
{
    unsigned int order;
    unsigned int original_order;
    unsigned long pfn;
    u64 flags;

    if (pool == NULL || page == NULL) {
        return;
    }

    flags = spin_lock_irqsave(&pool->lock);
    order = page->order;
    original_order = order;

    BUG_ON(page < pool->pages || page >= pool->pages + pool->nr_pages);
    BUG_ON(order >= BUDDY_MAX_ORDER);
    BUG_ON(page->flags & PAGE_FLAG_FREE);
    BUG_ON(page->slab != NULL);

    pfn = page_offset(pool, page);
    BUG_ON(pfn & ((1UL << order) - 1));

    while (order < BUDDY_MAX_ORDER - 1) {
        unsigned long buddy_pfn = pfn ^ (1UL << order);
        struct page *buddy;

        if (buddy_pfn >= pool->nr_pages) {
            break;
        }
        buddy = &pool->pages[buddy_pfn];
        if (!(buddy->flags & PAGE_FLAG_FREE) || buddy->order != order) {
            break;
        }

        list_del_init(&buddy->list);
        pool->free_lists[order].nr_free_blocks--;
        if (buddy_pfn < pfn) {
            struct page *old_head = page;

            page = buddy;
            pfn = buddy_pfn;
            old_head->flags = 0;
            old_head->order = 0;
            old_head->slab = NULL;
        } else {
            buddy->flags = 0;
            buddy->order = 0;
            buddy->slab = NULL;
        }
        order++;
    }

    page->order = order;
    page->flags |= PAGE_FLAG_FREE;
    page->slab = NULL;
    list_add_tail(&page->list, &pool->free_lists[order].free_list);
    pool->free_lists[order].nr_free_blocks++;
    pool->free_pages += 1UL << original_order;

    spin_unlock_irqrestore(&pool->lock, flags);
}

struct page *page_from_paddr(struct phys_mem_pool *pool, paddr_t paddr)
{
    unsigned long pfn;

    if (pool == NULL || paddr < pool->start ||
        paddr >= pool->start + pool->size) {
        return NULL;
    }
    pfn = (paddr - pool->start) >> BUDDY_PAGE_SHIFT;
    return &pool->pages[pfn];
}

struct page *page_from_virt(struct phys_mem_pool *pool, const void *ptr)
{
    return page_from_paddr(pool, virt_to_phys(ptr));
}

paddr_t page_to_paddr(struct phys_mem_pool *pool, const struct page *page)
{
    unsigned long pfn;

    if (pool == NULL || page == NULL || page < pool->pages ||
        page >= pool->pages + pool->nr_pages) {
        return 0;
    }
    pfn = page_offset(pool, page);
    return pool->start + (pfn << BUDDY_PAGE_SHIFT);
}

void *page_to_virt(struct phys_mem_pool *pool, const struct page *page)
{
    return phys_to_virt(page_to_paddr(pool, page));
}

unsigned long buddy_free_page_count(const struct phys_mem_pool *pool)
{
    return pool == NULL ? 0 : pool->free_pages;
}
