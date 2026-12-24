#pragma once

/* User-visible system call numbers (x8). */
#define SYS_DEBUG_PUTC 1
#define SYS_YIELD 2
#define SYS_IPC_SEND 3
#define SYS_IPC_RECV 4
#define SYS_THREAD_EXIT 5
#define SYS_GET_TICKS 6
#define SYS_CAP_REVOKE 7
#define SYS_GET_CPU 8
#define SYS_DEBUG_WRITE 9
#define SYS_CAP_COPY 10
#define SYS_ENDPOINT_CREATE 11
#define SYS_CAP_GRANT 12
#define SYS_THREAD_SPAWN 13
#define SYS_THREAD_START 14
#define SYS_THREAD_WAIT 15
#define SYS_CONSOLE_WRITE 16

/* Fixed-size inline message used by the first synchronous IPC ABI. */
#define IPC_MSG_WORDS 32
#define IPC_MSG_BYTES (IPC_MSG_WORDS * 8)

/* Small negative kernel return codes returned in x0. */
#define KERR_INVAL (-1L)
#define KERR_PERM (-2L)
#define KERR_EFAULT (-3L)
#define KERR_NOSYS (-4L)
