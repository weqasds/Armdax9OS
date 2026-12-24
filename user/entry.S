.section .text.entry, "ax"
.global _start
.type _start, %function
_start:
    /* x0 carries the bootstrap role (1 = pinger, 2 = ponger). */
    bl user_main
    mov x8, #5
    svc #0
1:
    b 1b
.size _start, .-_start
