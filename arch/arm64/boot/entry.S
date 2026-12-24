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

.section .text

/*
 * First code executed at the high virtual address. By now ttbr1_el1 maps the
 * kernel image and ttbr0_el1 still provides the low identity bootstrap map.
 */
ASM_FUNC_BEGIN(kernel_entry_high)
    ldr x1, =cpu_stacks
    mov x2, #KERNEL_STACK_BYTES
    add x3, x19, #1
    madd x1, x3, x2, x1
    mov sp, x1

    ldr x0, =exception_vectors
    msr vbar_el1, x0
    isb
    msr tpidr_el1, xzr

    cbnz x19, .Lhigh_secondary

    ldr x0, =__bss_start
    ldr x1, =__bss_end
.Lhigh_bss_loop:
    cmp x0, x1
    b.hs .Lhigh_bss_done
    str xzr, [x0], #8
    b .Lhigh_bss_loop
.Lhigh_bss_done:
    dsb sy
    isb

    mov x29, xzr
    mov x0, x20
    bl boot_main
    b .Lhigh_park

.Lhigh_secondary:
    ldr x0, =secondary_go
.Lhigh_secondary_wait:
    ldar w1, [x0]
    cbnz w1, .Lhigh_secondary_start
    wfe
    b .Lhigh_secondary_wait

.Lhigh_secondary_start:
    mov x0, x19
    bl secondary_start

.Lhigh_park:
    msr daifset, #0xf
.Lhigh_park_loop:
    wfi
    b .Lhigh_park_loop
ASM_FUNC_END(kernel_entry_high)
