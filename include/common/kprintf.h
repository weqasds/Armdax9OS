#pragma once

#include <common/types.h>
#include <stdarg.h>

#ifndef LOG_LEVEL
#define LOG_LEVEL 2
#endif

#define KLOG_ERROR 0
#define KLOG_INFO 1
#define KLOG_DEBUG 2

int kprintf(const char *fmt, ...);
int vkprintf(const char *fmt, va_list args);
int printf(const char *fmt, ...);
void console_init(void);
void console_write(const char *buf, size_t len);

/*
 * This is a small kernel-local formatter. On the ILP32 bare-metal ABI the
 * 'l'/'ll' length modifiers consume 64-bit kernel integers (u64/s64), while
 * 'z' consumes a native size_t.
 */

#if LOG_LEVEL >= KLOG_ERROR
#define kerror(fmt, ...) kprintf("[ERROR] " fmt, ##__VA_ARGS__)
#else
#define kerror(fmt, ...) ((void)0)
#endif

#if LOG_LEVEL >= KLOG_INFO
#define kinfo(fmt, ...) kprintf("[INFO] " fmt, ##__VA_ARGS__)
#else
#define kinfo(fmt, ...) ((void)0)
#endif

#if LOG_LEVEL >= KLOG_DEBUG
#define kdebug(fmt, ...) kprintf("[DEBUG] " fmt, ##__VA_ARGS__)
#else
#define kdebug(fmt, ...) ((void)0)
#endif
