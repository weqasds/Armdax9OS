#pragma once

#include <arch/arm64/system.h>
#include <common/types.h>

struct spin_lock {
    volatile u64 spin_slock;
} ALIGN(8);

void spin_lock_init(struct spin_lock *lock);
void spin_lock_acquire(struct spin_lock *lock);
void spin_lock_release(struct spin_lock *lock);
int spin_lock_try(struct spin_lock *lock);

static inline u64 spin_lock_irqsave(struct spin_lock *lock)
{
    u64 flags = arch_irq_save();

    spin_lock_acquire(lock);
    return flags;
}

static inline void spin_unlock_irqrestore(struct spin_lock *lock, u64 flags)
{
    spin_lock_release(lock);
    arch_irq_restore(flags);
}
