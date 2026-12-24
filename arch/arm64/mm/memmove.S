#include <common/asm.h>

ASM_FUNC_BEGIN(memmove)
    mov x3, x0
    cbz x2, .Lmemmove_done
    cmp x0, x1
    b.eq .Lmemmove_done
    b.lo .Lmemmove_forward
    add x4, x1, x2
    cmp x0, x4
    b.hs .Lmemmove_forward

    add x0, x0, x2
    add x1, x1, x2
.Lmemmove_backward_loop:
    ldrb w4, [x1, #-1]!
    strb w4, [x0, #-1]!
    subs x2, x2, #1
    b.ne .Lmemmove_backward_loop
    b .Lmemmove_done

.Lmemmove_forward:
    ldrb w4, [x1], #1
    strb w4, [x0], #1
    subs x2, x2, #1
    b.ne .Lmemmove_forward

.Lmemmove_done:
    mov x0, x3
    ret
ASM_FUNC_END(memmove)
