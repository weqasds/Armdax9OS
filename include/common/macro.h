#pragma once

#include <common/types.h>

#define ALIGN(n) __attribute__((aligned(n)))
#define PACKED __attribute__((packed))
#define USED __attribute__((used))
#define UNUSED __attribute__((unused))
#define NORETURN __attribute__((noreturn))
#define NOINLINE __attribute__((noinline))
#define ALWAYS_INLINE static inline __attribute__((always_inline))

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ROUND_UP(x, n) (((x) + (n) - 1) & ~((typeof(x))(n) - 1))
#define ROUND_DOWN(x, n) ((x) & ~((typeof(x))(n) - 1))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define IS_ALIGNED(x, a) (((x) & ((typeof(x))(a) - 1)) == 0)
#define BIT(x) (1ULL << (x))

#define MIN(x, y) ((x) < (y) ? (x) : (y))
#define MAX(x, y) ((x) > (y) ? (x) : (y))
#define CLAMP(x, lo, hi) MIN(MAX((x), (lo)), (hi))

#define offsetof(type, member) __builtin_offsetof(type, member)
#define container_of(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

#define barrier() __asm__ volatile("" ::: "memory")

NORETURN void panic(const char *fmt, ...);

#define BUG_ON(cond)                                              \
    do {                                                          \
        if (unlikely(cond)) {                                     \
            panic("BUG at %s:%d: %s", __FILE__, __LINE__, #cond); \
        }                                                         \
    } while (0)

#define BUG(fmt, ...) \
    panic("BUG at %s:%d: " fmt, __FILE__, __LINE__, ##__VA_ARGS__)
