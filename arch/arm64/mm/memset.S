#include <common/asm.h>

ASM_FUNC_BEGIN(memset)
    mov x3, x0
    and w1, w1, #0xff
    cbz x2, .Lmemset_done
.Lmemset_loop:
    strb w1, [x0], #1
    subs x2, x2, #1
    b.ne .Lmemset_loop
.Lmemset_done:
    mov x0, x3
    ret
ASM_FUNC_END(memset)
