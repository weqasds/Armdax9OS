#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <drivers/uart.h>
#include <kernel/irq.h>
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
    u64 source_address = RASPI3_LOCAL_IRQ_SOURCE(cpu);
    u32 source = mmio_read32(source_address);

    (void)regs;
    if (source & RASPI3_LOCAL_TIMER_IRQ_CNTPNS) {
        timer_handle_irq();
        source &= ~RASPI3_LOCAL_TIMER_IRQ_CNTPNS;
    }
    if (source != 0) {
        unhandled_irq_count++;
    }
}

u64 timer_unhandled_irqs(void)
{
    return unhandled_irq_count;
}

long do_syscall(struct pt_regs *regs)
{
    u64 number = regs->x[8];

    switch (number) {
    case 0: /* debug write: syscall(0, char) */
        uart_putc((char)regs->x[0]);
        return 0;
    case 1: /* monotonic timer tick counter */
        return (long)timer_ticks();
    case 2: /* current CPU id */
        return (long)(read_mpidr() & 0xff);
    default:
        return -1;
    }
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
