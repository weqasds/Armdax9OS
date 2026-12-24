#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/timer.h>
#include <platform/raspi3.h>

static volatile u64 tick_count;
static u64 timer_interval;
static u64 timer_clock_hz;

void timer_init(void)
{
    u64 control_address = (u64)phys_to_virt(RASPI3_LOCAL_TIMER_CNTL(0));
    u32 control;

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
    write_cntp_ctl(0);
    write_cntp_tval(timer_interval);
    write_cntp_ctl(1);

    control = mmio_read32(control_address);
    control |= RASPI3_LOCAL_TIMER_IRQ_CNTPNS;
    mmio_write32(control_address, control);
    isb();

    kinfo("timer: %lu Hz counter, %lu Hz ticks, reload=%lu\n",
          timer_clock_hz, (u64)TIMER_TICK_HZ, timer_interval);
}

void timer_handle_irq(void)
{
    tick_count++;
    write_cntp_tval(timer_interval);
}

u64 timer_ticks(void)
{
    return tick_count;
}

u64 timer_counter(void)
{
    return read_cntpct();
}

u64 timer_frequency(void)
{
    return timer_clock_hz;
}
