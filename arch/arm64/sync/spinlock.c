#include <common/lock.h>

void spin_lock_init(struct spin_lock *lock)
{
    lock->spin_slock = 0;
}

void spin_lock_acquire(struct spin_lock *lock)
{
    u32 value;
    u32 status;

    __asm__ volatile(
        "sevl\n"
        "1: wfe\n"
        "2: ldaxr %w0, [%2]\n"
        "cbnz %w0, 1b\n"
        "mov %w1, #1\n"
        "stxr %w0, %w1, [%2]\n"
        "cbnz %w0, 2b\n"
        : "=&r"(value), "=&r"(status)
        : "r"(&lock->spin_slock)
        : "memory");
}

void spin_lock_release(struct spin_lock *lock)
{
    __asm__ volatile("stlr wzr, [%0]" :: "r"(&lock->spin_slock) : "memory");
    sev();
}

int spin_lock_try(struct spin_lock *lock)
{
    u32 value;
    u32 status;

    __asm__ volatile(
        "ldaxr %w0, [%2]\n"
        "cbnz %w0, 1f\n"
        "mov %w0, #1\n"
        "stxr %w1, %w0, [%2]\n"
        "b 2f\n"
        "1:\n"
        "clrex\n"
        "mov %w1, #1\n"
        "2:\n"
        : "=&r"(value), "=&r"(status)
        : "r"(&lock->spin_slock)
        : "memory");

    return status == 0;
}
