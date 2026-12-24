#include <common/asm.h>

#define FRAME_SIZE 272

/*
 * struct pt_regs layout:
 *   x[0..30]  offset 0..240
 *   sp        offset 248
 *   elr       offset 256
 *   spsr      offset 264
 */
.macro DEFINE_VECTOR_HANDLER name, from_el0, vector_id
    .balign 4
    .type \name, %function
\name:
    sub sp, sp, #FRAME_SIZE
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]

    .if \from_el0
    mrs x0, sp_el0
    str x0, [sp, #248]
    .else
    add x0, sp, #FRAME_SIZE
    str x0, [sp, #248]
    .endif

    mrs x0, elr_el1
    str x0, [sp, #256]
    mrs x0, spsr_el1
    str x0, [sp, #264]

    mov x0, sp
    mov x1, #\vector_id
    bl trap_handler

    ldr x0, [sp, #256]
    msr elr_el1, x0
    ldr x0, [sp, #264]
    msr spsr_el1, x0
    .if \from_el0
    ldr x1, [sp, #248]
    msr sp_el0, x1
    .endif

    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    ldp x26, x27, [sp, #208]
    ldp x24, x25, [sp, #192]
    ldp x22, x23, [sp, #176]
    ldp x20, x21, [sp, #160]
    ldp x18, x19, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp, #0]
    add sp, sp, #FRAME_SIZE
    eret
    .size \name, .- \name
.endm

.section .text.vectors, "ax"
.balign 0x800
.global exception_vectors
.type exception_vectors, %object
exception_vectors:
    .balign 0x80
    b vec_el1t_sync
    .balign 0x80
    b vec_el1t_irq
    .balign 0x80
    b vec_el1t_fiq
    .balign 0x80
    b vec_el1t_serror

    .balign 0x80
    b vec_el1h_sync
    .balign 0x80
    b vec_el1h_irq
    .balign 0x80
    b vec_el1h_fiq
    .balign 0x80
    b vec_el1h_serror

    .balign 0x80
    b vec_el0_sync
    .balign 0x80
    b vec_el0_irq
    .balign 0x80
    b vec_el0_fiq
    .balign 0x80
    b vec_el0_serror

    .balign 0x80
    b vec_el0_aarch32_sync
    .balign 0x80
    b vec_el0_aarch32_irq
    .balign 0x80
    b vec_el0_aarch32_fiq
    .balign 0x80
    b vec_el0_aarch32_serror
.size exception_vectors, . - exception_vectors

.section .text

DEFINE_VECTOR_HANDLER vec_el1t_sync, 0, 0
DEFINE_VECTOR_HANDLER vec_el1t_irq, 0, 1
DEFINE_VECTOR_HANDLER vec_el1t_fiq, 0, 2
DEFINE_VECTOR_HANDLER vec_el1t_serror, 0, 3

DEFINE_VECTOR_HANDLER vec_el1h_sync, 0, 4
DEFINE_VECTOR_HANDLER vec_el1h_irq, 0, 5
DEFINE_VECTOR_HANDLER vec_el1h_fiq, 0, 6
DEFINE_VECTOR_HANDLER vec_el1h_serror, 0, 7

DEFINE_VECTOR_HANDLER vec_el0_sync, 1, 8
DEFINE_VECTOR_HANDLER vec_el0_irq, 1, 9
DEFINE_VECTOR_HANDLER vec_el0_fiq, 1, 10
DEFINE_VECTOR_HANDLER vec_el0_serror, 1, 11

DEFINE_VECTOR_HANDLER vec_el0_aarch32_sync, 1, 12
DEFINE_VECTOR_HANDLER vec_el0_aarch32_irq, 1, 13
DEFINE_VECTOR_HANDLER vec_el0_aarch32_fiq, 1, 14
DEFINE_VECTOR_HANDLER vec_el0_aarch32_serror, 1, 15

/*
 * First entry point for a freshly created user thread. cpu_switch_to sets sp
 * to the thread's initial pt_regs and returns here from its saved x30.
 */
.balign 4
.global ret_to_user
.type ret_to_user, %function
ret_to_user:
    ldr x0, [sp, #256]
    msr elr_el1, x0
    ldr x0, [sp, #264]
    msr spsr_el1, x0
    ldr x1, [sp, #248]
    msr sp_el0, x1
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    ldp x26, x27, [sp, #208]
    ldp x24, x25, [sp, #192]
    ldp x22, x23, [sp, #176]
    ldp x20, x21, [sp, #160]
    ldp x18, x19, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp, #0]
    add sp, sp, #272
    eret
.size ret_to_user, .-ret_to_user

/*
 * New threads inherit the scheduler lock from the CPU that first dispatches
 * them. Release it by hand before entering the initial user frame; the user
 * frame restores x0/x1 immediately afterwards.
 */
.balign 4
.global ret_to_user_unlock
.type ret_to_user_unlock, %function
ret_to_user_unlock:
    ldr x0, =scheduler_lock
    stlr wzr, [x0]
    sev
    b ret_to_user
.size ret_to_user_unlock, .-ret_to_user_unlock
