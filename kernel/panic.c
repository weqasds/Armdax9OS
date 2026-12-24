#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <common/types.h>
#include <stdarg.h>

void panic(const char *fmt, ...)
{
    va_list args;

    arch_irq_disable();
    kprintf("\n[PANIC] CPU%lu ", read_mpidr() & 0xff);
    va_start(args, fmt);
    vkprintf(fmt, args);
    va_end(args);
    kprintf("\n[PANIC] system halted\n");
    arch_halt();
    __builtin_unreachable();
}
