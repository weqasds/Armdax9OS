#include <arch/arm64/mmu.h>
#include <arch/arm64/system.h>
#include <common/atomic.h>
#include <common/kprintf.h>
#include <common/lock.h>
#include <common/macro.h>
#include <common/types.h>
#include <common/vars.h>
#include <drivers/uart.h>
#include <kernel/irq.h>
#include <kernel/timer.h>
#include <mm/mm.h>
#include <platform/raspi3.h>

#define CPU_OFFLINE 0U
#define CPU_ONLINE 1U

extern char __image_start[];
extern char __image_end[];
extern volatile u32 secondary_go;
extern int kernel_self_test(void);

volatile u32 online_mask;
volatile u32 cpu_status[PLAT_CPU_NUM];

static void smp_release_secondaries(void)
{
    u64 secondary_entry = KERNEL_BOOT_ENTRY_PHYS;
    u64 table1 = (u64)phys_to_virt(RASPI3_SPIN_TABLE_CPU1);
    u64 table2 = (u64)phys_to_virt(RASPI3_SPIN_TABLE_CPU2);
    u64 table3 = (u64)phys_to_virt(RASPI3_SPIN_TABLE_CPU3);

    /*
     * Raw kernel images are launched through the firmware/boot-stub, which
     * holds CPU1-3 in a spin table. Publish the physical entry address and
     * clean it to the point of coherency so those cores can enter _start.
     * With an ELF image QEMU starts all cores directly; these writes are
     * harmless scratch RAM in that path.
     */
    mmio_write64(table1, secondary_entry);
    mmio_write64(table2, secondary_entry);
    mmio_write64(table3, secondary_entry);
    __asm__ volatile("dc cvac, %0" :: "r"(table1) : "memory");
    __asm__ volatile("dc cvac, %0" :: "r"(table2) : "memory");
    __asm__ volatile("dc cvac, %0" :: "r"(table3) : "memory");
    dsb_sy();
    sev();

    dsb_ishst();
    atomic_store_release_u32(&secondary_go, 1);
    sev();
}

static void secondary_main(u64 cpu)
{
    if (cpu == 0 || cpu >= PLAT_CPU_NUM) {
        arch_halt();
    }
    cpu_status[cpu] = CPU_ONLINE;
    atomic_fetch_or_u32(&online_mask, 1U << cpu);

    for (;;) {
        wfi();
    }
}

void secondary_start(u64 cpu)
{
    secondary_main(cpu);
}

static void kernel_main(u64 boot_arg)
{
    u32 mask;
    u64 spins = 0;
    u64 next_heartbeat;
    int test_result;

    cpu_status[0] = CPU_ONLINE;
    atomic_fetch_or_u32(&online_mask, 1U);

    while ((atomic_load_acquire_u32(&online_mask) & 0x0eU) != 0x0eU &&
           spins < 2000000UL) {
        spins++;
    }
    mask = atomic_load_acquire_u32(&online_mask);

    kinfo("ArmDax9OS: CPU0 boot_arg=0x%lx, phys image [0x%lx, 0x%lx)\n",
          boot_arg, virt_to_phys(__image_start), virt_to_phys(__image_end));
    kinfo("smp: %u/%u CPUs online, mask=0x%x\n",
          (u32)__builtin_popcount(mask), (u32)PLAT_CPU_NUM, mask);

    test_result = kernel_self_test();
    if (test_result != 0) {
        kprintf("[ERROR] self-tests failed; continuing in diagnostic mode\n");
    }

    arch_irq_enable();
    next_heartbeat = timer_ticks() + TIMER_TICK_HZ;
    kprintf("KERNEL_ALIVE ticks=%lu online=0x%x\n",
            timer_ticks(), atomic_load_acquire_u32(&online_mask));
    kinfo("ArmDax9OS: entering idle loop (IRQs enabled, WFI)\n");

    for (;;) {
        u64 now;

        wfi();
        now = timer_ticks();
        if (now >= next_heartbeat) {
            kprintf("KERNEL_ALIVE ticks=%lu online=0x%x\n",
                    now, atomic_load_acquire_u32(&online_mask));
            next_heartbeat = now + TIMER_TICK_HZ;
        }
    }
}

void boot_main(u64 boot_arg)
{
    uart_init();
    kprintf("\n");
    kinfo("ArmDax9OS bootstrap: CPU0 at EL%lu\n", read_currentel() >> 2);

    install_exception_vectors();
    boot_mmu_print_info();
    mm_init();
    timer_init();
    smp_release_secondaries();
    kernel_main(boot_arg);
}
