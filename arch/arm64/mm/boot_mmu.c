#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <common/vars.h>
#include <platform/raspi3.h>

#define PTE_VALID (1ULL << 0)
#define PTE_TABLE (1ULL << 1)
#define PTE_AF (1ULL << 10)
#define PTE_SH_INNER (3ULL << 8)
#define PTE_ATTR_NORMAL (0ULL << 2)
#define PTE_ATTR_DEVICE (1ULL << 2)
#define PTE_PXN (1ULL << 53)
#define PTE_UXN (1ULL << 54)

#define TABLE_ENTRIES 512
#define TABLE_ADDR_MASK 0x0000fffffffff000ULL

static u64 ttbr0_l0[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr0_l1[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr0_l2[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr1_l0[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr1_l1[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr1_l2[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr0_local_l2[TABLE_ENTRIES] ALIGN(4096);
static u64 ttbr1_local_l2[TABLE_ENTRIES] ALIGN(4096);

_Static_assert(((KBASE >> 39) & 0x1ff) == 256,
               "KBASE must start in the upper half of a 48-bit address space");

static u64 table_descriptor(const u64 *table)
{
    return ((u64)table & TABLE_ADDR_MASK) | PTE_VALID | PTE_TABLE;
}

static void clear_table(u64 *table)
{
    for (unsigned int i = 0; i < TABLE_ENTRIES; i++) {
        table[i] = 0;
    }
}

static u64 normal_flags(int executable)
{
    u64 flags = PTE_VALID | PTE_AF | PTE_SH_INNER | PTE_ATTR_NORMAL | PTE_UXN;

    if (!executable) {
        flags |= PTE_PXN;
    }
    return flags;
}

static u64 device_flags(void)
{
    return PTE_VALID | PTE_AF | PTE_SH_INNER | PTE_ATTR_DEVICE | PTE_PXN | PTE_UXN;
}

static void build_boot_tables(void)
{
    clear_table(ttbr0_l0);
    clear_table(ttbr0_l1);
    clear_table(ttbr0_l2);
    clear_table(ttbr1_l0);
    clear_table(ttbr1_l1);
    clear_table(ttbr1_l2);
    clear_table(ttbr0_local_l2);
    clear_table(ttbr1_local_l2);

    ttbr0_l0[0] = table_descriptor(ttbr0_l1);
    ttbr0_l1[0] = table_descriptor(ttbr0_l2);
    ttbr0_l1[1] = table_descriptor(ttbr0_local_l2);
    ttbr1_l0[256] = table_descriptor(ttbr1_l1);
    ttbr1_l1[0] = table_descriptor(ttbr1_l2);
    ttbr1_l1[1] = table_descriptor(ttbr1_local_l2);

    /*
     * The ARM-local peripherals start exactly at 1 GiB, so they need a
     * second-level table under L1 index 1 in both translation regimes.
     */
    ttbr0_local_l2[0] = RASPI3_LOCAL_PERIPHERAL_BASE | device_flags();
    ttbr1_local_l2[0] = RASPI3_LOCAL_PERIPHERAL_BASE | device_flags();

    for (u64 i = 0; i < TABLE_ENTRIES; i++) {
        u64 pa = i << PMD_SHIFT;
        u64 low_flags;
        u64 high_flags;

        if (pa < RASPI3_RAM_END) {
            low_flags = normal_flags(1);
            high_flags = normal_flags(0);
        } else {
            low_flags = device_flags();
            high_flags = device_flags();
        }

        ttbr0_l2[i] = pa | low_flags;
        ttbr1_l2[i] = pa | high_flags;
    }
}

static u64 build_tcr(void)
{
    u64 mmfr0;
    u64 parange;
    u64 tcr = 0;

    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    parange = mmfr0 & 0xf;
    if (parange > 5) {
        parange = 5;
    }

    /* 48-bit input VA space, 4 KiB granule on both translation regimes. */
    tcr |= (16ULL << 0);  /* T0SZ */
    tcr |= (16ULL << 16); /* T1SZ */
    tcr |= (1ULL << 8) | (1ULL << 10) | (3ULL << 12);   /* WBWA, inner shareable */
    tcr |= (1ULL << 24) | (1ULL << 26) | (3ULL << 28);
    tcr |= (0ULL << 14);  /* TG0 = 4 KiB */
    tcr |= (2ULL << 30);  /* TG1 = 4 KiB */
    tcr |= (parange << 32);

    return tcr;
}

static void program_mmu_registers(void)
{
    u64 mair = 0xffULL | (0x04ULL << 8) | (0x44ULL << 16);
    u64 tcr = build_tcr();
    u64 ttbr0 = ((u64)ttbr0_l0) & TABLE_ADDR_MASK;
    u64 ttbr1 = ((u64)ttbr1_l0) & TABLE_ADDR_MASK;
    u64 sctlr;

    dsb_ish();
    isb();

    __asm__ volatile("msr mair_el1, %0" :: "r"(mair));
    __asm__ volatile("msr tcr_el1, %0" :: "r"(tcr));
    isb();
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"(ttbr0));
    __asm__ volatile("msr ttbr1_el1, %0" :: "r"(ttbr1));
    isb();
    __asm__ volatile("tlbi vmalle1\n dsb ish\n isb" ::: "memory");

    sctlr = read_sctlr_el1();
    /* A, SA, SA0, WXN, EE, E0E off; M, C, I on. */
    sctlr &= ~((1ULL << 1) | (1ULL << 3) | (1ULL << 4) | (1ULL << 19) |
               (1ULL << 24) | (1ULL << 25));
    sctlr |= (1ULL << 0) | (1ULL << 2) | (1ULL << 12);
    write_sctlr_el1(sctlr);

    dsb_sy();
    isb();
    __asm__ volatile("ic ialluis\n dsb ish\n isb" ::: "memory");
}

void boot_mmu_init(void)
{
    build_boot_tables();
    dsb_sy();
    program_mmu_registers();
    kinfo("mmu: identity map + direct map at 0x%lx (RAM, MMIO, local IRQ)\n",
          KBASE);
}

void boot_mmu_activate_secondary(void)
{
    dsb_ish();
    isb();
    program_mmu_registers();
}

void boot_mmu_print_info(void)
{
    u64 mair;

    __asm__ volatile("mrs %0, mair_el1" : "=r"(mair));
    kdebug("mmu: TTBR0=%016lx TTBR1=%016lx\n",
           read_ttbr0_el1(), read_ttbr1_el1());
    kdebug("mmu: TCR=%016lx MAIR=%016lx SCTLR=%016lx\n",
           read_tcr_el1(), mair, read_sctlr_el1());
}
