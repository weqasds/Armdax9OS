#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/atomic.h>
#include <common/list.h>
#include <common/lock.h>
#include <common/macro.h>
#include <common/types.h>
#include <mm/buddy.h>
#include <mm/kmalloc.h>
#include <mm/mm.h>
#include <mm/slab.h>

#define SLAB_CLASS_COUNT 7
#define SLAB_MAX_OBJECT_SIZE 1024UL

static const size_t slab_class_sizes[SLAB_CLASS_COUNT] = {
    16, 32, 64, 128, 256, 512, 1024,
};

struct slab {
    struct list_head list;
    void *freelist;
    unsigned int inuse;
    unsigned int total;
    unsigned int class_index;
};

struct kmem_cache {
    struct spin_lock lock;
    struct list_head partial;
    struct list_head full;
    size_t object_size;
};

static struct kmem_cache caches[SLAB_CLASS_COUNT];

static unsigned int slab_class_index(size_t size)
{
    for (unsigned int i = 0; i < SLAB_CLASS_COUNT; i++) {
        if (size <= slab_class_sizes[i]) {
            return i;
        }
    }
    return SLAB_CLASS_COUNT;
}

static struct slab *slab_create(unsigned int class_index)
{
    struct kmem_cache *cache = &caches[class_index];
    struct page *page;
    struct slab *slab;
    char *base;
    unsigned int header_size;
    unsigned int object_count;

    page = buddy_alloc_pages(&global_mem_pool, 0);
    if (page == NULL) {
        return NULL;
    }

    base = page_to_virt(&global_mem_pool, page);
    slab = (struct slab *)base;
    header_size = ROUND_UP(sizeof(struct slab), cache->object_size);
    object_count = (PAGE_SIZE - header_size) / cache->object_size;
    if (object_count == 0) {
        buddy_free_pages(&global_mem_pool, page);
        return NULL;
    }

    slab->freelist = NULL;
    slab->inuse = 0;
    slab->total = object_count;
    slab->class_index = class_index;
    init_list_head(&slab->list);

    for (unsigned int i = 0; i < object_count; i++) {
        void *object = base + header_size + i * cache->object_size;

        *(void **)object = slab->freelist;
        slab->freelist = object;
    }

    page->slab = slab;
    return slab;
}

void slab_init(void)
{
    for (unsigned int i = 0; i < SLAB_CLASS_COUNT; i++) {
        spin_lock_init(&caches[i].lock);
        init_list_head(&caches[i].partial);
        init_list_head(&caches[i].full);
        caches[i].object_size = slab_class_sizes[i];
    }
}

void *slab_alloc(size_t size)
{
    unsigned int class_index;
    struct kmem_cache *cache;
    struct slab *slab;
    void *object;
    u64 flags;

    if (size == 0 || size > SLAB_MAX_OBJECT_SIZE) {
        return NULL;
    }
    class_index = slab_class_index(size);
    if (class_index >= SLAB_CLASS_COUNT) {
        return NULL;
    }
    cache = &caches[class_index];

    flags = spin_lock_irqsave(&cache->lock);
    if (list_empty(&cache->partial)) {
        slab = slab_create(class_index);
        if (slab == NULL) {
            spin_unlock_irqrestore(&cache->lock, flags);
            return NULL;
        }
        list_add(&slab->list, &cache->partial);
    }

    slab = list_first_entry(&cache->partial, struct slab, list);
    object = slab->freelist;
    BUG_ON(object == NULL);
    slab->freelist = *(void **)object;
    slab->inuse++;
    if (slab->freelist == NULL) {
        list_move_tail(&slab->list, &cache->full);
    }
    spin_unlock_irqrestore(&cache->lock, flags);
    return object;
}

void *kmalloc(size_t size)
{
    unsigned int order = 0;
    struct page *page;

    if (size == 0) {
        return NULL;
    }
    if (size <= SLAB_MAX_OBJECT_SIZE) {
        return slab_alloc(size);
    }

    while ((PAGE_SIZE << order) < size) {
        order++;
    }
    if (order >= BUDDY_MAX_ORDER) {
        return NULL;
    }
    page = buddy_alloc_pages(&global_mem_pool, order);
    if (page == NULL) {
        return NULL;
    }
    page->slab = NULL;
    return page_to_virt(&global_mem_pool, page);
}

void *kzalloc(size_t size)
{
    void *ptr = kmalloc(size);

    if (ptr != NULL) {
        memset(ptr, 0, size);
    }
    return ptr;
}

void slab_free(void *ptr)
{
    struct page *page;
    struct slab *slab;
    struct kmem_cache *cache;
    bool was_full;
    u64 flags;

    if (ptr == NULL) {
        return;
    }
    if (!is_direct_map_address(ptr)) {
        BUG("kfree on non-direct-map pointer %p", ptr);
    }

    page = page_from_virt(&global_mem_pool, ptr);
    if (page == NULL) {
        BUG("kfree on pointer outside physical pool: %p", ptr);
    }

    if (page->slab == NULL) {
        buddy_free_pages(&global_mem_pool, page);
        return;
    }

    slab = (struct slab *)page->slab;
    BUG_ON(slab->class_index >= SLAB_CLASS_COUNT);
    BUG_ON(slab->inuse == 0);
    cache = &caches[slab->class_index];

    flags = spin_lock_irqsave(&cache->lock);
    was_full = slab->freelist == NULL;
    *(void **)ptr = slab->freelist;
    slab->freelist = ptr;
    slab->inuse--;
    if (was_full) {
        list_move_tail(&slab->list, &cache->partial);
    }
    spin_unlock_irqrestore(&cache->lock, flags);
}

void kfree(void *ptr)
{
    slab_free(ptr);
}
