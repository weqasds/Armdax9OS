#include <common/asm.h>

ASM_FUNC_BEGIN(memcpy)
    mov x3, x0
    cbz x2, .Lmemcpy_done
.Lmemcpy_loop:
    ldrb w4, [x1], #1
    strb w4, [x0], #1
    subs x2, x2, #1
    b.ne .Lmemcpy_loop
.Lmemcpy_done:
    mov x0, x3
    ret
ASM_FUNC_END(memcpy)
