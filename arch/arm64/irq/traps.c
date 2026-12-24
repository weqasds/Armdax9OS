#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/irq.h>
#include <kernel/thread.h>
#include <kernel/timer.h>
#include <platform/raspi3.h>

static volatile u64 unhandled_irq_count;

void install_exception_vectors(void)
{
    __asm__ volatile("msr vbar_el1, %0" :: "r"((u64)exception_vectors));
    isb();
}

void handle_irq(struct pt_regs *regs)
{
    u32 cpu = (u32)(read_mpidr() & 0xff);
    u64 source_address = (u64)phys_to_virt(RASPI3_LOCAL_IRQ_SOURCE(cpu));
    u32 source = mmio_read32(source_address);

    (void)regs;
    if (source & RASPI3_LOCAL_TIMER_IRQ_CNTPNS) {
        timer_handle_irq();
        source &= ~RASPI3_LOCAL_TIMER_IRQ_CNTPNS;
    }
    if (source & RASPI3_LOCAL_MAILBOX_IRQ0) {
        u64 clear_address =
            (u64)phys_to_virt(RASPI3_LOCAL_MBOX_RDCLR(cpu, 0));

        mmio_write32(clear_address, 1U);
        dsb_ishst();
        source &= ~RASPI3_LOCAL_MAILBOX_IRQ0;
    }
    if (source != 0) {
        unhandled_irq_count++;
    }
}

u64 timer_unhandled_irqs(void)
{
    return unhandled_irq_count;
}

static void dump_registers(const struct pt_regs *regs)
{
    for (unsigned int i = 0; i < 31; i += 2) {
        if (i == 30) {
            kprintf("x30=%016lx\n", regs->x[30]);
        } else {
            kprintf("x%02u=%016lx x%02u=%016lx\n",
                    i, regs->x[i], i + 1, regs->x[i + 1]);
        }
    }
    kprintf("sp=%016lx elr=%016lx spsr=%016lx\n",
            regs->sp, regs->elr, regs->spsr);
}

void trap_handler(struct pt_regs *regs, u64 vector)
{
    u64 esr = read_esr_el1();
    u64 far = read_far_el1();
    u64 ec = (esr >> 26) & 0x3f;
    u64 iss = esr & 0x1ffffff;

    if (vector == VEC_EL1T_IRQ || vector == VEC_EL1H_IRQ ||
        vector == VEC_EL0_IRQ || vector == VEC_EL0_AARCH32_IRQ) {
        handle_irq(regs);
        if (vector == VEC_EL0_IRQ) {
            scheduler_preempt_from_irq();
        }
        return;
    }

    if ((vector == VEC_EL0_SYNC && ec == 0x15) ||
        (vector == VEC_EL0_AARCH32_SYNC && ec == 0x11)) {
        regs->x[0] = (u64)do_syscall(regs);
        return;
    }

    arch_irq_disable();
    kprintf("\n[FATAL] unhandled exception on cpu%lu\n", read_mpidr() & 0xff);
    kprintf("vector=%lu esr=%016lx ec=0x%lx iss=0x%lx\n",
            vector, esr, ec, iss);
    kprintf("far=%016lx elr=%016lx spsr=%016lx\n",
            far, regs->elr, regs->spsr);
    dump_registers(regs);
    panic("unrecoverable exception");
}
