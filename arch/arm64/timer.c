#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/atomic.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/thread.h>
#include <kernel/timer.h>
#include <platform/raspi3.h>

static volatile u64 tick_count;
static u64 timer_interval;
static u64 timer_clock_hz;

void timer_init_cpu(u32 cpu)
{
    u64 control_address = (u64)phys_to_virt(RASPI3_LOCAL_TIMER_CNTL(cpu));
    u64 mailbox_control = (u64)phys_to_virt(RASPI3_LOCAL_MBOX_CTRL(cpu));
    u32 control;

    write_cntp_ctl(0);
    write_cntp_tval(timer_interval);
    write_cntp_ctl(1);

    control = mmio_read32(control_address);
    control |= RASPI3_LOCAL_TIMER_IRQ_CNTPNS;
    mmio_write32(control_address, control);
    /* Core mailbox 0 is used as the cross-core scheduler wakeup IPI. */
    mmio_write32(mailbox_control, 1U);
    isb();
}

void timer_init(void)
{
    timer_clock_hz = read_cntfrq();
    if (timer_clock_hz == 0) {
        timer_clock_hz = 62500000UL;
        write_cntfrq(timer_clock_hz);
    }

    timer_interval = timer_clock_hz / TIMER_TICK_HZ;
    if (timer_interval == 0) {
        timer_interval = 1;
    }
    tick_count = 0;
    timer_init_cpu(0);

    kinfo("timer: %lu Hz counter, %lu Hz per-CPU ticks, reload=%lu\n",
          timer_clock_hz, (u64)TIMER_TICK_HZ, timer_interval);
}

void timer_handle_irq(void)
{
    u32 cpu = (u32)(read_mpidr() & 0xff);

    atomic_fetch_add_u64(&tick_count, 1);
    write_cntp_tval(timer_interval);
    scheduler_timer_tick(cpu);
}

u64 timer_ticks(void)
{
    return atomic_load_acquire_u64(&tick_count);
}

u64 timer_counter(void)
{
    return read_cntpct();
}

u64 timer_frequency(void)
{
    return timer_clock_hz;
}
