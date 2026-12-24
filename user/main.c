typedef unsigned long long u64;
typedef long long s64;

#define SYS_DEBUG_PUTC 1
#define SYS_IPC_SEND 3
#define SYS_IPC_RECV 4
#define SYS_THREAD_EXIT 5

#define CAP_SLOT_ENDPOINT 1
#define PING_MAGIC 0x50494e47ULL
#define PONG_MAGIC 0x504f4e47ULL
#define ROUND_TRIPS 4ULL
#define KERR_PERM (-2LL)

static inline s64 syscall1(u64 number, u64 arg0)
{
    register u64 x0 __asm__("x0") = arg0;
    register u64 x8 __asm__("x8") = number;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
    return (s64)x0;
}

static inline s64 syscall2(u64 number, u64 arg0, u64 arg1)
{
    register u64 x0 __asm__("x0") = arg0;
    register u64 x1 __asm__("x1") = arg1;
    register u64 x8 __asm__("x8") = number;

    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x8)
                     : "memory");
    return (s64)x0;
}

static void debug_puts(const char *text)
{
    while (*text != '\0') {
        syscall1(SYS_DEBUG_PUTC, (u64)(unsigned char)*text);
        text++;
    }
}

static void task_ping(void)
{
    u64 ok = 1;
    u64 probe[4] = { 0, 0, 0, 0 };

    debug_puts("[user] pinger online\n");
    /* Slot 7 is not populated: the kernel must reject this capability handle. */
    if (syscall2(SYS_IPC_SEND, 7, (u64)probe) != KERR_PERM) {
        ok = 0;
    }
    for (u64 sequence = 0; sequence < ROUND_TRIPS; sequence++) {
        u64 request[4] = { PING_MAGIC, sequence, 0, 0 };
        u64 reply[4] = { 0, 0, 0, 0 };

        if (syscall2(SYS_IPC_SEND, CAP_SLOT_ENDPOINT, (u64)request) < 0) {
            ok = 0;
        }
        if (syscall2(SYS_IPC_RECV, CAP_SLOT_ENDPOINT, (u64)reply) < 0) {
            ok = 0;
        }
        if (reply[0] != PONG_MAGIC || reply[1] != sequence) {
            ok = 0;
        }
        debug_puts("[user] pinger received pong\n");
    }
    debug_puts(ok ? "USER_IPC_TEST: PASS (4 round trips)\n"
                  : "USER_IPC_TEST: FAIL\n");
    syscall1(SYS_THREAD_EXIT, ok ? 0 : 1);
    for (;;) {
    }
}

static void task_pong(void)
{
    debug_puts("[user] ponger online\n");
    for (u64 sequence = 0; sequence < ROUND_TRIPS; sequence++) {
        u64 request[4] = { 0, 0, 0, 0 };
        u64 reply[4] = { PONG_MAGIC, sequence, 0, 0 };

        if (syscall2(SYS_IPC_RECV, CAP_SLOT_ENDPOINT, (u64)request) < 0 ||
            request[0] != PING_MAGIC || request[1] != sequence) {
            debug_puts("USER_IPC_TEST: FAIL\n");
            syscall1(SYS_THREAD_EXIT, 2);
        }
        debug_puts("[user] ponger received ping\n");
        if (syscall2(SYS_IPC_SEND, CAP_SLOT_ENDPOINT, (u64)reply) < 0) {
            debug_puts("USER_IPC_TEST: FAIL\n");
            syscall1(SYS_THREAD_EXIT, 3);
        }
    }
    debug_puts("[user] ponger done\n");
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}

void user_main(u64 role)
{
    if (role == 1) {
        task_ping();
    } else {
        task_pong();
    }
    syscall1(SYS_THREAD_EXIT, 0xff);
    for (;;) {
    }
}
