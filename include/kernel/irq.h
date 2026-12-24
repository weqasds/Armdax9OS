#pragma once

#include <common/types.h>

enum exception_vector {
    VEC_EL1T_SYNC = 0,
    VEC_EL1T_IRQ,
    VEC_EL1T_FIQ,
    VEC_EL1T_SERROR,
    VEC_EL1H_SYNC,
    VEC_EL1H_IRQ,
    VEC_EL1H_FIQ,
    VEC_EL1H_SERROR,
    VEC_EL0_SYNC,
    VEC_EL0_IRQ,
    VEC_EL0_FIQ,
    VEC_EL0_SERROR,
    VEC_EL0_AARCH32_SYNC,
    VEC_EL0_AARCH32_IRQ,
    VEC_EL0_AARCH32_FIQ,
    VEC_EL0_AARCH32_SERROR,
};

struct pt_regs {
    u64 x[31];
    u64 sp;
    u64 elr;
    u64 spsr;
};

extern char exception_vectors[];

void install_exception_vectors(void);
void handle_irq(struct pt_regs *regs);
void trap_handler(struct pt_regs *regs, u64 vector);
long do_syscall(struct pt_regs *regs);
