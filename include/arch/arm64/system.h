#pragma once

#include <common/types.h>

static inline __attribute__((always_inline)) void isb(void)
{
    __asm__ volatile("isb" ::: "memory");
}

static inline __attribute__((always_inline)) void dsb_sy(void)
{
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline __attribute__((always_inline)) void dsb_ish(void)
{
    __asm__ volatile("dsb ish" ::: "memory");
}

static inline __attribute__((always_inline)) void dsb_ishst(void)
{
    __asm__ volatile("dsb ishst" ::: "memory");
}

static inline void dmb_ish(void)
{
    __asm__ volatile("dmb ish" ::: "memory");
}

static inline void wfe(void)
{
    __asm__ volatile("wfe" ::: "memory");
}

static inline void wfi(void)
{
    __asm__ volatile("wfi" ::: "memory");
}

static inline void sev(void)
{
    __asm__ volatile("sev" ::: "memory");
}

static inline u64 read_currentel(void)
{
    u64 value;

    __asm__ volatile("mrs %0, CurrentEL" : "=r"(value));
    return value;
}

static inline u64 read_mpidr(void)
{
    u64 value;

    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(value));
    return value;
}

static inline u64 read_cntfrq(void)
{
    u64 value;

    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(value));
    return value;
}

static inline void write_cntfrq(u64 value)
{
    __asm__ volatile("msr cntfrq_el0, %0" :: "r"(value));
    isb();
}

static inline u64 read_cntpct(void)
{
    u64 value;

    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(value));
    return value;
}

static inline void write_cntp_tval(u64 value)
{
    __asm__ volatile("msr cntp_tval_el0, %0" :: "r"(value));
}

static inline void write_cntp_ctl(u64 value)
{
    __asm__ volatile("msr cntp_ctl_el0, %0" :: "r"(value));
    isb();
}

static inline u64 read_cntp_ctl(void)
{
    u64 value;

    __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(value));
    return value;
}

static inline u64 read_esr_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, esr_el1" : "=r"(value));
    return value;
}

static inline u64 read_far_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, far_el1" : "=r"(value));
    return value;
}

static inline u64 read_spsr_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, spsr_el1" : "=r"(value));
    return value;
}

static inline u64 read_ttbr0_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, ttbr0_el1" : "=r"(value));
    return value;
}

static inline u64 read_ttbr1_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, ttbr1_el1" : "=r"(value));
    return value;
}

static inline u64 read_tcr_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, tcr_el1" : "=r"(value));
    return value;
}

static inline u64 read_sctlr_el1(void)
{
    u64 value;

    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(value));
    return value;
}

static inline void write_sctlr_el1(u64 value)
{
    __asm__ volatile("msr sctlr_el1, %0" :: "r"(value) : "memory");
    isb();
}

static inline u64 arch_irq_save(void)
{
    u64 flags;

    __asm__ volatile("mrs %0, daif" : "=r"(flags));
    __asm__ volatile("msr daifset, #2" ::: "memory");
    return flags;
}

static inline void arch_irq_restore(u64 flags)
{
    __asm__ volatile("msr daif, %0" :: "r"(flags) : "memory");
}

static inline void arch_irq_enable(void)
{
    __asm__ volatile("msr daifclr, #2" ::: "memory");
}

static inline void arch_irq_disable(void)
{
    __asm__ volatile("msr daifset, #2" ::: "memory");
}

static inline void arch_halt(void)
{
    arch_irq_disable();
    for (;;) {
        wfi();
    }
}

static inline u32 mmio_read32(u64 address)
{
    return *(volatile u32 *)address;
}

static inline void mmio_write32(u64 address, u32 value)
{
    *(volatile u32 *)address = value;
}

static inline u64 mmio_read64(u64 address)
{
    return *(volatile u64 *)address;
}

static inline void mmio_write64(u64 address, u64 value)
{
    *(volatile u64 *)address = value;
}
