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

#define ELF_PT_LOAD 1U
#define ELF_PF_X 1U
#define ELF_PF_W 2U
#define ELF_PF_R 4U

struct elf64_ehdr {
    u8 e_ident[16];
    u16 e_type;
    u16 e_machine;
    u32 e_version;
    u64 e_entry;
    u64 e_phoff;
    u64 e_shoff;
    u32 e_flags;
    u16 e_ehsize;
    u16 e_phentsize;
    u16 e_phnum;
    u16 e_shentsize;
    u16 e_shnum;
    u16 e_shstrndx;
};

struct elf64_phdr {
    u32 p_type;
    u32 p_flags;
    u64 p_offset;
    u64 p_vaddr;
    u64 p_paddr;
    u64 p_filesz;
    u64 p_memsz;
    u64 p_align;
};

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
    as->entry = USER_IMAGE_BASE;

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

static u64 elf_segment_flags(u32 flags)
{
    u64 page_flags;

    if (flags & ELF_PF_W) {
        page_flags = PTE_AP_USER_RW | PTE_PXN | PTE_UXN;
    } else {
        page_flags = PTE_AP_USER_RO | PTE_PXN;
        if (!(flags & ELF_PF_X)) {
            page_flags |= PTE_UXN;
        }
    }
    return page_flags;
}

int aspace_create_from_elf(struct aspace **out, const void *image, size_t image_size)
{
    const u8 *bytes = (const u8 *)image;
    const struct elf64_ehdr *ehdr;
    const struct elf64_phdr *phdrs;
    struct aspace *as;
    void *root;
    void *stack;

    if (out == NULL || image == NULL || image_size < sizeof(struct elf64_ehdr)) {
        return -1;
    }
    ehdr = (const struct elf64_ehdr *)bytes;
    if (ehdr->e_ident[0] != 0x7f || ehdr->e_ident[1] != 'E' ||
        ehdr->e_ident[2] != 'L' || ehdr->e_ident[3] != 'F' ||
        ehdr->e_ident[4] != 2 || ehdr->e_ident[5] != 1 ||
        ehdr->e_type != 2 || ehdr->e_machine != 183 ||
        ehdr->e_phentsize != sizeof(struct elf64_phdr) ||
        ehdr->e_phnum == 0 ||
        ehdr->e_phoff > image_size ||
        (u64)ehdr->e_phnum * sizeof(struct elf64_phdr) >
            image_size - ehdr->e_phoff) {
        return -1;
    }
    phdrs = (const struct elf64_phdr *)(bytes + ehdr->e_phoff);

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
    as->entry = ehdr->e_entry;

    for (unsigned int i = 0; i < ehdr->e_phnum; i++) {
        const struct elf64_phdr *ph = &phdrs[i];
        u64 seg_start;
        u64 seg_end;
        u64 flags;

        if (ph->p_type != ELF_PT_LOAD || ph->p_memsz == 0) {
            continue;
        }
        if ((ph->p_flags & ELF_PF_W) && (ph->p_flags & ELF_PF_X)) {
            goto fail;
        }
        if (ph->p_filesz > ph->p_memsz || ph->p_offset > image_size ||
            ph->p_filesz > image_size - ph->p_offset ||
            ph->p_vaddr + ph->p_memsz < ph->p_vaddr) {
            goto fail;
        }
        if ((ph->p_vaddr & (PAGE_SIZE - 1)) !=
            (ph->p_offset & (PAGE_SIZE - 1))) {
            goto fail;
        }

        flags = elf_segment_flags(ph->p_flags);
        seg_start = ph->p_vaddr & PAGE_MASK;
        seg_end = ROUND_UP(ph->p_vaddr + ph->p_memsz, PAGE_SIZE);
        for (u64 va = seg_start; va < seg_end; va += PAGE_SIZE) {
            void *frame = alloc_pages(0);
            u64 page_end = va + PAGE_SIZE;
            u64 copy_start;
            u64 copy_end;

            if (frame == NULL) {
                goto fail;
            }
            memset(frame, 0, PAGE_SIZE);
            if (aspace_translate(as, va) != 0) {
                free_pages(frame, 0);
                goto fail;
            }

            copy_start = MAX(va, ph->p_vaddr);
            copy_end = MIN(page_end, ph->p_vaddr + ph->p_filesz);
            if (copy_start < copy_end) {
                u64 file_offset = ph->p_offset + (copy_start - ph->p_vaddr);
                memcpy((u8 *)frame + (copy_start - va),
                       bytes + file_offset, copy_end - copy_start);
            }
            if (map_user_page(as, va, virt_to_phys(frame), flags) != 0) {
                free_pages(frame, 0);
                goto fail;
            }
        }
    }

    stack = alloc_pages(0);
    if (stack == NULL) {
        goto fail;
    }
    memset(stack, 0, PAGE_SIZE);
    if (map_user_page(as, USER_STACK_BASE, virt_to_phys(stack),
                      USER_STACK_FLAGS) != 0) {
        free_pages(stack, 0);
        goto fail;
    }
    if (as->entry == 0 || aspace_translate(as, as->entry) == 0) {
        goto fail;
    }

    *out = as;
    return 0;

fail:
    aspace_destroy(as);
    return -1;
}

static int clone_table_level(const u64 *source, u64 **out, int level,
                             vaddr_t base)
{
    u64 *destination = alloc_table();

    if (destination == NULL) {
        return -1;
    }
    for (unsigned int i = 0; i < 512; i++) {
        u64 entry = source[i];

        if (!(entry & PTE_VALID)) {
            continue;
        }
        if (level < 3) {
            u64 *child;
            vaddr_t child_base =
                base + ((u64)i << (39U - (unsigned int)level * 9U));

            if (clone_table_level((const u64 *)phys_to_virt(entry & PTE_ADDR_MASK),
                                  &child, level + 1, child_base) != 0) {
                return -1;
            }
            destination[i] = virt_to_phys(child) | (entry & ~PTE_ADDR_MASK);
        } else {
            void *frame = alloc_pages(0);
            vaddr_t va = base + ((u64)i << PAGE_SHIFT);

            if (frame == NULL) {
                return -1;
            }
            memcpy(frame, phys_to_virt(entry & PTE_ADDR_MASK), PAGE_SIZE);
            if (va == USER_STACK_BASE) {
                memset(frame, 0, PAGE_SIZE);
            }
            destination[i] = virt_to_phys(frame) | (entry & ~PTE_ADDR_MASK);
        }
    }
    *out = destination;
    return 0;
}

int aspace_clone_user(const struct aspace *source, struct aspace **out)
{
    struct aspace *clone;
    u64 *root;

    if (source == NULL || out == NULL) {
        return -1;
    }
    clone = kzalloc(sizeof(*clone));
    if (clone == NULL) {
        return -1;
    }
    if (clone_table_level((const u64 *)phys_to_virt(source->ttbr0),
                          &root, 0, 0) != 0) {
        kfree(clone);
        return -1;
    }
    clone->ttbr0 = virt_to_phys(root);
    clone->entry = source->entry;
    *out = clone;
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
    vaddr_t limit = USER_STACK_TOP;
    /* Reads may come from image or stack; writes are restricted to the stack. */
    vaddr_t lower = to_kernel ? USER_IMAGE_BASE : USER_STACK_BASE;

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
