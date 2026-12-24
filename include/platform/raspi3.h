#pragma once

#define RASPI3_CPU_NUM 4
#ifndef PLAT_CPU_NUM
#define PLAT_CPU_NUM RASPI3_CPU_NUM
#endif

#define RASPI3_RAM_BASE 0x00000000UL
#define RASPI3_RAM_END 0x3f000000UL
#define RASPI3_GPU_RESERVED (32UL << 20)
#define RASPI3_USABLE_RAM_END (RASPI3_RAM_END - RASPI3_GPU_RESERVED)

#define RASPI3_PERIPHERAL_BASE 0x3f000000UL
#define RASPI3_LOCAL_PERIPHERAL_BASE 0x40000000UL

/* BCM2836/BCM2837 ARM-local interrupt controller. */
#define RASPI3_LOCAL_TIMER_CNTL(cpu) \
    (RASPI3_LOCAL_PERIPHERAL_BASE + 0x40 + (cpu) * 4)
#define RASPI3_LOCAL_IRQ_SOURCE(cpu) \
    (RASPI3_LOCAL_PERIPHERAL_BASE + 0x60 + (cpu) * 4)
#define RASPI3_LOCAL_TIMER_IRQ_CNTPNS (1U << 1)
#define RASPI3_LOCAL_MBOX_CTRL(cpu) \
    (RASPI3_LOCAL_PERIPHERAL_BASE + 0x50 + (cpu) * 4)
#define RASPI3_LOCAL_MBOX_SET(cpu, box) \
    (RASPI3_LOCAL_PERIPHERAL_BASE + 0x80 + (cpu) * 0x10 + (box) * 4)
#define RASPI3_LOCAL_MBOX_RDCLR(cpu, box) \
    (RASPI3_LOCAL_PERIPHERAL_BASE + 0xc0 + (cpu) * 0x10 + (box) * 4)
#define RASPI3_LOCAL_MAILBOX_IRQ0 (1U << 4)

/* PL011 UART0, wired to QEMU's first -serial chardev. */
#define RASPI3_PL011_BASE (RASPI3_PERIPHERAL_BASE + 0x201000)
#define PL011_CLOCK_HZ 48000000UL
#define PL011_BAUD_RATE 115200UL

#define RASPI3_GPFSEL1 (RASPI3_PERIPHERAL_BASE + 0x200004)

/* Firmware spin-table slots inspected by the boot stub on secondary cores. */
#define RASPI3_SPIN_TABLE_CPU1 0xe0UL
#define RASPI3_SPIN_TABLE_CPU2 0xe8UL
#define RASPI3_SPIN_TABLE_CPU3 0xf0UL

/* Physical load/entry address of the raw kernel image. */
#define KERNEL_BOOT_ENTRY_PHYS 0x80000UL
