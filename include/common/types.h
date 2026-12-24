#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint64_t u64;
typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;

typedef int64_t s64;
typedef int32_t s32;
typedef int16_t s16;
typedef int8_t s8;

typedef u64 paddr_t;
typedef u64 vaddr_t;
typedef bool bool_;
typedef u64 clock_t;

#define CACHELINE_SZ 64
