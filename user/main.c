typedef unsigned long long u64;
typedef long long s64;

#define SYS_IPC_SEND 3
#define SYS_IPC_RECV 4
#define SYS_THREAD_EXIT 5
#define SYS_CAP_REVOKE 7
#define SYS_DEBUG_WRITE 9
#define SYS_ENDPOINT_CREATE 11
#define SYS_CAP_GRANT 12
#define SYS_THREAD_SPAWN 13
#define SYS_THREAD_START 14
#define SYS_THREAD_WAIT 15

#define CAP_SLOT_IPC 1
#define CAP_RIGHT_SEND 1ULL
#define CAP_RIGHT_RECV 2ULL
#define IPC_WORDS 32
#define PING_MAGIC 0x50494e47ULL
#define PONG_MAGIC 0x504f4e47ULL
#define ROUND_TRIPS 4ULL
#define KERR_INVAL (-1LL)
#define EXPECTED_INIT_MARKER 0x1111222233334445ULL

static volatile u64 writable_marker = 0x1111222233334444ULL;
static u64 bss_marker;

static inline s64 syscall0(u64 number)
{
    register u64 x0 __asm__("x0") = 0;
    register u64 x8 __asm__("x8") = number;

    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
    return (s64)x0;
}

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

static inline s64 syscall5(u64 number, u64 arg0, u64 arg1, u64 arg2,
                           u64 arg3, u64 arg4)
{
    register u64 x0 __asm__("x0") = arg0;
    register u64 x1 __asm__("x1") = arg1;
    register u64 x2 __asm__("x2") = arg2;
    register u64 x3 __asm__("x3") = arg3;
    register u64 x4 __asm__("x4") = arg4;
    register u64 x8 __asm__("x8") = number;

    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x8)
                     : "memory");
    return (s64)x0;
}

static u64 string_length(const char *text)
{
    u64 length = 0;

    while (text[length] != '\0') {
        length++;
    }
    return length;
}

static void debug_puts(const char *text)
{
    syscall2(SYS_DEBUG_WRITE, (u64)text, string_length(text));
}

static void debug_kv(const char *label, u64 value)
{
    char buffer[96];
    char digits[24];
    u64 position = 0;
    u64 count = 0;

    while (label[position] != '\0' && position < 72) {
        buffer[position] = label[position];
        position++;
    }
    do {
        digits[count++] = (char)('0' + (value % 10));
        value /= 10;
    } while (value != 0);
    while (count > 0) {
        buffer[position++] = digits[--count];
    }
    buffer[position++] = '\n';
    syscall2(SYS_DEBUG_WRITE, (u64)buffer, position);
}

static void worker_ping(u64 arg)
{
    u64 ok = 1;
    u64 expected = EXPECTED_INIT_MARKER;
    u64 requests[IPC_WORDS];
    u64 replies[IPC_WORDS];

    (void)arg;
    if (writable_marker != expected || bss_marker != 0) {
        ok = 0;
    }
    writable_marker = 0xdead0001ULL;
    bss_marker = 0xbeef0001ULL;
    debug_puts("[worker] pinger online\n");

    for (u64 sequence = 0; sequence < ROUND_TRIPS; sequence++) {
        for (u64 i = 0; i < IPC_WORDS; i++) {
            requests[i] = 0;
            replies[i] = 0;
        }
        requests[0] = PING_MAGIC;
        requests[1] = sequence;
        if (syscall2(SYS_IPC_SEND, CAP_SLOT_IPC, (u64)requests) < 0 ||
            syscall2(SYS_IPC_RECV, CAP_SLOT_IPC, (u64)replies) < 0 ||
            replies[0] != PONG_MAGIC || replies[1] != sequence) {
            ok = 0;
        }
    }
    syscall1(SYS_THREAD_EXIT, ok ? 0 : 1);
    for (;;) {
    }
}

static void worker_pong(u64 arg)
{
    u64 ok = 1;
    u64 requests[IPC_WORDS];
    u64 replies[IPC_WORDS];

    (void)arg;
    if (writable_marker != EXPECTED_INIT_MARKER || bss_marker != 0) {
        ok = 0;
    }
    writable_marker = 0xdead0002ULL;
    bss_marker = 0xbeef0002ULL;
    debug_puts("[worker] ponger online\n");

    for (u64 sequence = 0; sequence < ROUND_TRIPS; sequence++) {
        for (u64 i = 0; i < IPC_WORDS; i++) {
            requests[i] = 0;
            replies[i] = 0;
        }
        replies[0] = PONG_MAGIC;
        replies[1] = sequence;
        if (syscall2(SYS_IPC_RECV, CAP_SLOT_IPC, (u64)requests) < 0 ||
            requests[0] != PING_MAGIC || requests[1] != sequence ||
            syscall2(SYS_IPC_SEND, CAP_SLOT_IPC, (u64)replies) < 0) {
            ok = 0;
        }
    }
    syscall1(SYS_THREAD_EXIT, ok ? 0 : 1);
    for (;;) {
    }
}

static void init_main(void)
{
    u64 ok = 1;
    u64 ping_status = 0xffff;
    u64 pong_status = 0xffff;
    long endpoint_slot;
    long ping_tid;
    long pong_tid;

    debug_puts("[init] ELF64 init running in EL0\n");
    writable_marker = EXPECTED_INIT_MARKER;
    bss_marker = 0;

    endpoint_slot = syscall0(SYS_ENDPOINT_CREATE);
    if (endpoint_slot < 0) {
        ok = 0;
        goto done;
    }
    debug_kv("[init] endpoint capability slot=", (u64)endpoint_slot);

    ping_tid = syscall2(SYS_THREAD_SPAWN, (u64)worker_ping, 1);
    pong_tid = syscall2(SYS_THREAD_SPAWN, (u64)worker_pong, 2);
    if (ping_tid < 0 || pong_tid < 0) {
        ok = 0;
        goto done;
    }
    debug_kv("[init] spawned pinger tid=", (u64)ping_tid);
    debug_kv("[init] spawned ponger tid=", (u64)pong_tid);

    if (syscall5(SYS_CAP_GRANT, (u64)ping_tid, (u64)endpoint_slot,
                 CAP_SLOT_IPC, CAP_RIGHT_SEND | CAP_RIGHT_RECV, 0) != 0 ||
        syscall5(SYS_CAP_GRANT, (u64)pong_tid, (u64)endpoint_slot,
                 CAP_SLOT_IPC, CAP_RIGHT_SEND | CAP_RIGHT_RECV, 0) != 0) {
        ok = 0;
    }
    if (syscall1(SYS_THREAD_START, (u64)ping_tid) != 0 ||
        syscall1(SYS_THREAD_START, (u64)pong_tid) != 0) {
        ok = 0;
    }

    if (syscall2(SYS_THREAD_WAIT, (u64)ping_tid, (u64)&ping_status) != 0 ||
        syscall2(SYS_THREAD_WAIT, (u64)pong_tid, (u64)&pong_status) != 0 ||
        ping_status != 0 || pong_status != 0) {
        ok = 0;
    }
    if (writable_marker != EXPECTED_INIT_MARKER || bss_marker != 0) {
        ok = 0;
    }
    if (syscall1(SYS_THREAD_START, (u64)ping_tid) != KERR_INVAL) {
        ok = 0;
    }
    if (syscall1(SYS_CAP_REVOKE, (u64)endpoint_slot) != 0) {
        ok = 0;
    }

done:
    debug_puts(ok ? "THREAD_API_TEST: PASS\n" : "THREAD_API_TEST: FAIL\n");
    syscall1(SYS_THREAD_EXIT, ok ? 0 : 1);
    for (;;) {
    }
}

void user_main(u64 role)
{
    if (role == 0) {
        init_main();
    }
    syscall1(SYS_THREAD_EXIT, 0xff);
    for (;;) {
    }
}
