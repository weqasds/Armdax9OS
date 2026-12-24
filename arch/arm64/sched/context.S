#include <common/asm.h>

/*
 * void cpu_switch_to(struct cpu_context *prev, struct cpu_context *next)
 *
 * Saves the callee-saved register set and kernel stack pointer of the
 * outgoing thread, then restores the incoming thread's context. A new thread
 * uses x30 = ret_to_user and sp = its initial exception frame.
 */
ASM_FUNC_BEGIN(cpu_switch_to)
    stp x19, x20, [x0, #0]
    stp x21, x22, [x0, #16]
    stp x23, x24, [x0, #32]
    stp x25, x26, [x0, #48]
    stp x27, x28, [x0, #64]
    stp x29, x30, [x0, #80]
    mov x9, sp
    str x9, [x0, #96]

    ldp x19, x20, [x1, #0]
    ldp x21, x22, [x1, #16]
    ldp x23, x24, [x1, #32]
    ldp x25, x26, [x1, #48]
    ldp x27, x28, [x1, #64]
    ldp x29, x30, [x1, #80]
    ldr x9, [x1, #96]
    mov sp, x9
    ret
ASM_FUNC_END(cpu_switch_to)
