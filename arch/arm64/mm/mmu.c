#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/kprintf.h>

void boot_mmu_print_info(void)
{
    u64 mair;

    __asm__ volatile("mrs %0, mair_el1" : "=r"(mair));
    kdebug("mmu: TTBR0=%016lx TTBR1=%016lx\n",
           read_ttbr0_el1(), read_ttbr1_el1());
    kdebug("mmu: TCR=%016lx MAIR=%016lx SCTLR=%016lx\n",
           read_tcr_el1(), mair, read_sctlr_el1());
}
