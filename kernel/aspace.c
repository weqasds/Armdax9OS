#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/macro.h>
#include <kernel/aspace.h>
#include <mm/kmalloc.h>
#include <mm/mm.h>

#define PTE_VALID (1ULL << 0)
#define PTE_TABLE (1ULL << 1)
#define PTE_AF (1ULL << 10)
#define PTE_nG (1ULL << 11)
#define PTE_SH_INNER (3ULL << 8)
#define PTE_PXN (1ULL << 53)
#define PTE_UXN (1ULL << 54)
#define PTE_AP_USER_RW (1ULL << 6)
#define PTE_AP_USER_RO ((1ULL << 6) | (1ULL << 7))
#define PTE_ADDR_MASK 0x0000fffffffff000ULL

#define USER_CODE_FLAGS (PTE_AP_USER_RO | PTE_PXN)
#define USER_STACK_FLAGS (PTE_AP_USER_RW | PTE_PXN | PTE_UXN)

static u64 *alloc_table(void)
{
    void *page = alloc_pages(0);

    if (page == NULL) {
        return NULL;
    }
    memset(page, 0, PAGE_SIZE);
    return (u64 *)page;
}

static int map_user_page(struct aspace *as, vaddr_t va, paddr_t pa, u64 flags)
{
    u64 *table;

    if (!IS_ALIGNED(va, PAGE_SIZE) || !IS_ALIGNED(pa, PAGE_SIZE)) {
        return -1;
    }

    table = (u64 *)phys_to_virt(as->ttbr0);
    for (int level = 0; level < 3; level++) {
        unsigned int shift = 39U - (unsigned int)level * 9U;
        unsigned int index = (unsigned int)((va >> shift) & 0x1ffU);
        u64 entry = table[index];

        if (!(entry & PTE_VALID)) {
            u64 *next = alloc_table();

            if (next == NULL) {
                return -1;
            }
            entry = virt_to_phys(next) | PTE_VALID | PTE_TABLE;
            table[index] = entry;
            dsb_ishst();
        } else if (!(entry & PTE_TABLE)) {
            return -1;
        }
        table = (u64 *)phys_to_virt(entry & PTE_ADDR_MASK);
    }

    unsigned int index = (unsigned int)((va >> PAGE_SHIFT) & 0x1ffU);
    if (table[index] & PTE_VALID) {
        return -1;
    }
    table[index] = (pa & PTE_ADDR_MASK) | flags | PTE_VALID | PTE_TABLE |
                   PTE_AF | PTE_SH_INNER | PTE_nG;
    dsb_ishst();
    return 0;
}

int aspace_create_user(struct aspace **out, const void *image, size_t image_size)
{
    struct aspace *as;
    void *root;
    void *stack;

    if (out == NULL || image == NULL || image_size == 0) {
        return -1;
    }

    as = kzalloc(sizeof(*as));
    if (as == NULL) {
        return -1;
    }
    root = alloc_pages(0);
    if (root == NULL) {
        kfree(as);
        return -1;
    }
    memset(root, 0, PAGE_SIZE);
    as->ttbr0 = virt_to_phys(root);

    for (size_t offset = 0; offset < image_size; offset += PAGE_SIZE) {
        void *frame = alloc_pages(0);
        size_t chunk = image_size - offset;

        if (frame == NULL) {
            return -1;
        }
        if (chunk > PAGE_SIZE) {
            chunk = PAGE_SIZE;
        }
        memset(frame, 0, PAGE_SIZE);
        memcpy(frame, (const u8 *)image + offset, chunk);
        if (map_user_page(as, USER_IMAGE_BASE + offset,
                          virt_to_phys(frame), USER_CODE_FLAGS) != 0) {
            return -1;
        }
    }

    stack = alloc_pages(0);
    if (stack == NULL) {
        return -1;
    }
    memset(stack, 0, PAGE_SIZE);
    if (map_user_page(as, USER_STACK_BASE, virt_to_phys(stack),
                      USER_STACK_FLAGS) != 0) {
        return -1;
    }

    *out = as;
    return 0;
}

paddr_t aspace_translate(const struct aspace *as, vaddr_t va)
{
    u64 *table;
    u64 entry;

    if (as == NULL) {
        return 0;
    }
    table = (u64 *)phys_to_virt(as->ttbr0);
    for (int level = 0; level < 3; level++) {
        unsigned int shift = 39U - (unsigned int)level * 9U;
        unsigned int index = (unsigned int)((va >> shift) & 0x1ffU);

        entry = table[index];
        if (!(entry & PTE_VALID) || !(entry & PTE_TABLE)) {
            return 0;
        }
        table = (u64 *)phys_to_virt(entry & PTE_ADDR_MASK);
    }

    entry = table[(va >> PAGE_SHIFT) & 0x1ffU];
    if (!(entry & PTE_VALID) || !(entry & PTE_TABLE)) {
        return 0;
    }
    return (entry & PTE_ADDR_MASK) | (va & (PAGE_SIZE - 1));
}

static void free_table_level(u64 *table, int level)
{
    for (unsigned int i = 0; i < 512; i++) {
        u64 entry = table[i];
        paddr_t pa;

        if (!(entry & PTE_VALID)) {
            continue;
        }
        pa = entry & PTE_ADDR_MASK;
        if (level < 3) {
            if (!(entry & PTE_TABLE)) {
                BUG("unexpected block mapping in user page table");
            }
            free_table_level((u64 *)phys_to_virt(pa), level + 1);
        } else {
            if (!(entry & PTE_TABLE)) {
                BUG("unexpected block descriptor in user L3 table");
            }
            free_pages(phys_to_virt(pa), 0);
        }
    }
    free_pages(table, 0);
}

void aspace_destroy(struct aspace *as)
{
    if (as == NULL) {
        return;
    }
    /* The caller guarantees this aspace is no longer current on any CPU. */
    free_table_level((u64 *)phys_to_virt(as->ttbr0), 0);
    kfree(as);
}

static int copy_user_to_kernel(const struct aspace *as, void *dst,
                               vaddr_t user_src, size_t len, bool to_kernel)
{
    u8 *kernel = (u8 *)dst;
    vaddr_t limit = to_kernel ? USER_STACK_TOP : USER_STACK_TOP;
    vaddr_t lower = to_kernel ? USER_STACK_BASE : USER_IMAGE_BASE;

    if (len == 0) {
        return 0;
    }
    if (user_src < lower || user_src >= limit || len > limit - user_src) {
        return -1;
    }

    while (len > 0) {
        paddr_t pa = aspace_translate(as, user_src);
        size_t chunk;
        u8 *mapped;

        if (pa == 0) {
            return -1;
        }
        chunk = PAGE_SIZE - (size_t)(user_src & (PAGE_SIZE - 1));
        if (chunk > len) {
            chunk = len;
        }
        mapped = (u8 *)phys_to_virt(pa);
        if (to_kernel) {
            memcpy(kernel, mapped, chunk);
        } else {
            memcpy(mapped, kernel, chunk);
        }
        kernel += chunk;
        user_src += chunk;
        len -= chunk;
    }
    return 0;
}

int copy_from_user(const struct aspace *as, void *dst, vaddr_t user_src, size_t len)
{
    return copy_user_to_kernel(as, dst, user_src, len, true);
}

int copy_to_user(const struct aspace *as, vaddr_t user_dst, const void *src, size_t len)
{
    return copy_user_to_kernel(as, (void *)src, user_dst, len, false);
}

void aspace_switch(const struct aspace *as)
{
    u64 ttbr0 = as->ttbr0;

    __asm__ volatile("msr ttbr0_el1, %0" :: "r"(ttbr0) : "memory");
    isb();
    __asm__ volatile("tlbi vmalle1\n dsb ish\n isb" ::: "memory");
}
