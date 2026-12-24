#pragma once

#include <common/types.h>

/*
 * The kernel runs on its low identity mapping during bring-up. The high half
 * is a direct map of the first 1 GiB of physical memory.
 */
#define KBASE 0xffff800000000000ULL
#define DIRECT_MAP_SIZE 0x40000000ULL

#define PAGE_SHIFT 12
#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define PMD_SHIFT 21
#define PMD_SIZE (1UL << PMD_SHIFT)

void boot_mmu_init(void);
void boot_mmu_activate_secondary(void);
void boot_mmu_print_info(void);

static inline void *phys_to_virt(paddr_t pa)
{
    return (void *)(KBASE + pa);
}

static inline paddr_t virt_to_phys(const void *va)
{
    u64 address = (u64)va;

    return address >= KBASE ? address - KBASE : address;
}

static inline bool is_direct_map_address(const void *ptr)
{
    return (u64)ptr >= KBASE && (u64)ptr < KBASE + DIRECT_MAP_SIZE;
}
