#pragma once

#include <common/types.h>

static inline u32 atomic_load_acquire_u32(volatile u32 *ptr)
{
    u32 value;

    __asm__ volatile("ldar %w0, [%1]" : "=r"(value) : "r"(ptr) : "memory");
    return value;
}

static inline void atomic_store_release_u32(volatile u32 *ptr, u32 value)
{
    __asm__ volatile("stlr %w0, [%1]" :: "r"(value), "r"(ptr) : "memory");
}

static inline u32 atomic_fetch_or_u32(volatile u32 *ptr, u32 value)
{
    u32 old;
    u32 updated;
    u32 status;

    do {
        __asm__ volatile(
            "ldaxr %w0, [%3]\n"
            "orr %w1, %w0, %w4\n"
            "stlxr %w2, %w1, [%3]\n"
            : "=&r"(old), "=&r"(updated), "=&r"(status)
            : "r"(ptr), "r"(value)
            : "memory");
    } while (status != 0);

    return old;
}
