#include <common/asm.h>
#include <platform/raspi3.h>

#define BOOT_STACK_BYTES 0x2000

/*
 * Low-identity bootstrap data and stack. These sections are discarded from
 * the runtime address space once every CPU has moved to the high-half kernel.
 */
.section .boot.data, "aw", %progbits
.balign 8
.global boot_go_secondaries
boot_go_secondaries:
    .word 0
    .word 0

.section .boot.bss, "aw", %nobits
.balign 16
.global boot_cpu_stacks
boot_cpu_stacks:
    .space PLAT_CPU_NUM * BOOT_STACK_BYTES

.section .boot.text, "ax"

ASM_FUNC_BEGIN(_start)
    msr daifset, #0xf

    /* Keep the loader-provided DTB/boot argument across the EL drop. */
    mov x20, x0

    mrs x19, mpidr_el1
    and x19, x19, #0xff
    cmp x19, #PLAT_CPU_NUM
    b.hs .Lboot_park

    bl switch_to_el1

    /*
     * EL1 has a banked SP_EL1. Install the low bootstrap stack only after
     * eret has selected EL1h, while the identity map is still the only map.
     */
    ldr x1, =boot_cpu_stacks
    mov x2, #BOOT_STACK_BYTES
    add x3, x19, #1
    madd x1, x3, x2, x1
    mov sp, x1

    cbnz x19, .Lboot_secondary

    bl boot_mmu_build_tables
    dsb sy
    bl boot_mmu_enable_primary

    /* Publish the boot tables to CPUs held at the firmware spin table. */
    ldr x0, =boot_go_secondaries
    mov w1, #1
    stlr w1, [x0]
    dsb sy
    sev
    b .Lenter_high

.Lboot_secondary:
    ldr x0, =boot_go_secondaries
.Lboot_wait_tables:
    ldar w1, [x0]
    cbnz w1, .Lboot_enable_secondary
    wfe
    b .Lboot_wait_tables

.Lboot_enable_secondary:
    bl boot_mmu_enable_secondary

.Lenter_high:
    /* x19 (CPU id) and x20 (boot argument) survive the address-space switch. */
    ldr x0, =kernel_entry_high
    br x0

.Lboot_park:
    msr daifset, #0xf
.Lboot_park_loop:
    wfi
    b .Lboot_park_loop
ASM_FUNC_END(_start)

/*
 * Drop from EL3/EL2 to EL1h. This routine does not touch memory or the stack
 * and preserves x19/x20/x30.
 */
ASM_FUNC_BEGIN(switch_to_el1)
    mrs x9, CurrentEL
    lsr x9, x9, #2
    cmp x9, #3
    b.eq .Lfrom_el3
    cmp x9, #2
    b.eq .Lfrom_el2

    mov x9, #(3 << 20)
    msr cpacr_el1, x9
    isb
    ret

.Lfrom_el3:
    mov x9, #(1 << 0)
    orr x9, x9, #(1 << 8)
    orr x9, x9, #(1 << 10)
    msr scr_el3, x9

    adr x9, .Lel1_entry
    msr elr_el3, x9
    mov x9, #0x3c5
    msr spsr_el3, x9

    mrs x9, cnthctl_el2
    orr x9, x9, #3
    msr cnthctl_el2, x9
    msr cntvoff_el2, xzr
    mov x9, #0x33ff
    msr cptr_el2, x9
    mov x9, #(3 << 20)
    msr cpacr_el1, x9
    mov x9, #(1 << 31)
    msr hcr_el2, x9
    isb
    eret

.Lfrom_el2:
    mrs x9, cnthctl_el2
    orr x9, x9, #3
    msr cnthctl_el2, x9
    msr cntvoff_el2, xzr
    mov x9, #0x33ff
    msr cptr_el2, x9
    mov x9, #(3 << 20)
    msr cpacr_el1, x9
    mov x9, #(1 << 31)
    msr hcr_el2, x9

    adr x9, .Lel1_entry
    msr elr_el2, x9
    mov x9, #0x3c5
    msr spsr_el2, x9
    isb
    eret

.Lel1_entry:
    ret
ASM_FUNC_END(switch_to_el1)
