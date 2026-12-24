#include <common/asm.h>
#include <platform/raspi3.h>

#define KERNEL_STACK_BYTES 0x4000

.section .stacks, "aw", %nobits
.balign 4096
.global cpu_stacks
cpu_stacks:
    .space PLAT_CPU_NUM * KERNEL_STACK_BYTES

.section .data
.balign 8
.global secondary_go
secondary_go:
    .word 0
    .word 0

.section .text.boot, "ax"

ASM_FUNC_BEGIN(_start)
    msr daifset, #0xf

    /* Preserve the boot argument supplied by the loader. */
    mov x20, x0

    mrs x19, mpidr_el1
    and x19, x19, #0xff
    cmp x19, #PLAT_CPU_NUM
    b.hs .Lpark

    /* switch_to_el1 does not touch the stack and preserves x19/x20/x30. */
    bl switch_to_el1

    /*
     * EL1 has its own banked SP_EL1; the stack installed before an EL3/EL2
     * eret is not visible once PSTATE.SP selects SP_EL1.
     */
    ldr x1, =cpu_stacks
    mov x2, #KERNEL_STACK_BYTES
    add x3, x19, #1
    madd x1, x3, x2, x1
    mov sp, x1

    ldr x0, =exception_vectors
    msr vbar_el1, x0
    isb

    cbnz x19, .Lsecondary_wait

    /* CPU0 clears BSS before releasing secondary cores. */
    ldr x0, =__bss_start
    ldr x1, =__bss_end
.Lbss_loop:
    cmp x0, x1
    b.hs .Lbss_done
    str xzr, [x0], #8
    b .Lbss_loop
.Lbss_done:
    dsb sy
    isb

    msr tpidr_el1, x19
    mov x0, x20
    bl boot_main
    b .Lpark

.Lsecondary_wait:
    ldr x0, =secondary_go
.Lsecondary_spin:
    ldar w1, [x0]
    cbnz w1, .Lsecondary_start
    wfe
    b .Lsecondary_spin

.Lsecondary_start:
    msr tpidr_el1, x19
    mov x0, x19
    bl secondary_start

.Lpark:
    msr daifset, #0xf
.Lpark_loop:
    wfi
    b .Lpark_loop
ASM_FUNC_END(_start)

/*
 * Drop from EL3/EL2 to EL1h. The caller's stack, x19, x20 and x30 survive.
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
    /* NS=1, HCE=1, RW=1: enter non-secure AArch64 EL2/EL1. */
    mov x9, #(1 << 0)
    orr x9, x9, #(1 << 8)
    orr x9, x9, #(1 << 10)
    msr scr_el3, x9

    adr x9, .Lel1_entry
    msr elr_el3, x9
    mov x9, #0x3c5
    msr spsr_el3, x9

    /* EL2 state can be programmed from EL3 before dropping to EL1. */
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
