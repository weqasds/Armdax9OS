#pragma once

#include <arch/arm64/mmu.h>
#include <common/types.h>

#define USER_IMAGE_BASE 0x20000000ULL
#define USER_STACK_BASE 0x70000000ULL
#define USER_STACK_TOP (USER_STACK_BASE + PAGE_SIZE)

struct aspace {
    paddr_t ttbr0;
    vaddr_t entry;
};

int aspace_create_user(struct aspace **out, const void *image, size_t image_size);
int aspace_create_from_elf(struct aspace **out, const void *image, size_t image_size);
int aspace_clone_user(const struct aspace *source, struct aspace **out);
void aspace_destroy(struct aspace *as);
paddr_t aspace_translate(const struct aspace *as, vaddr_t va);
int copy_from_user(const struct aspace *as, void *dst, vaddr_t user_src, size_t len);
int copy_to_user(const struct aspace *as, vaddr_t user_dst, const void *src, size_t len);
void aspace_switch(const struct aspace *as);
