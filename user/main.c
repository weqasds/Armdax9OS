typedef unsigned long long u64;
typedef long long s64;

#define SYS_IPC_SEND 3
#define SYS_IPC_RECV 4
#define SYS_THREAD_EXIT 5
#define SYS_CAP_REVOKE 7
#define SYS_GET_CPU 8
#define SYS_DEBUG_WRITE 9
#define SYS_CAP_COPY 10

#define CAP_SLOT_SOURCE 1
#define CAP_SLOT_IPC 2
#define CAP_RIGHT_SEND 1ULL
#define CAP_RIGHT_RECV 2ULL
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

static inline s64 syscall3(u64 number, u64 arg0, u64 arg1, u64 arg2)
{
    register u64 x0 __asm__("x0") = arg0;
    register u64 x1 __asm__("x1") = arg1;
    register u64 x2 __asm__("x2") = arg2;
    register u64 x8 __asm__("x8") = number;

    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x8)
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

static void task_spinner(void)
{
    u64 cpu = (u64)syscall1(SYS_GET_CPU, 0);
    volatile u64 state = 1;

    debug_kv("[user] spinner online cpu=", cpu);
    for (;;) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    }
}

static void task_ping(const char *online_label, const char *pass_label)
{
    u64 ok = 1;
    u64 cpu = (u64)syscall1(SYS_GET_CPU, 0);

    debug_kv(online_label, cpu);
    if (syscall3(SYS_CAP_COPY, CAP_SLOT_IPC, CAP_SLOT_SOURCE,
                 CAP_RIGHT_SEND | CAP_RIGHT_RECV) != 0) {
        ok = 0;
    }
    for (u64 sequence = 0; sequence < ROUND_TRIPS; sequence++) {
        u64 request[4] = { PING_MAGIC, sequence, 0, 0 };
        u64 reply[4] = { 0, 0, 0, 0 };

        if (syscall2(SYS_IPC_SEND, CAP_SLOT_IPC, (u64)request) < 0) {
            ok = 0;
        }
        if (syscall2(SYS_IPC_RECV, CAP_SLOT_IPC, (u64)reply) < 0) {
            ok = 0;
        }
        if (reply[0] != PONG_MAGIC || reply[1] != sequence) {
            ok = 0;
        }
    }

    u64 probe[4] = { 0, 0, 0, 0 };
    if (syscall1(SYS_CAP_REVOKE, CAP_SLOT_SOURCE) != 0) {
        ok = 0;
    }
    if (syscall2(SYS_IPC_SEND, CAP_SLOT_SOURCE, (u64)probe) != KERR_PERM) {
        ok = 0;
    }
    if (syscall1(SYS_CAP_REVOKE, CAP_SLOT_IPC) != 0) {
        ok = 0;
    }
    if (syscall2(SYS_IPC_SEND, CAP_SLOT_IPC, (u64)probe) != KERR_PERM) {
        ok = 0;
    }

    cpu = (u64)syscall1(SYS_GET_CPU, 0);
    if (ok) {
        debug_kv(pass_label, cpu);
    } else {
        debug_puts("USER_IPC_TEST: FAIL\n");
    }
    syscall1(SYS_THREAD_EXIT, ok ? 0 : 1);
    for (;;) {
    }
}

static void task_pong(const char *online_label, const char *done_label)
{
    debug_kv(online_label, (u64)syscall1(SYS_GET_CPU, 0));
    for (u64 sequence = 0; sequence < ROUND_TRIPS; sequence++) {
        u64 request[4] = { 0, 0, 0, 0 };
        u64 reply[4] = { PONG_MAGIC, sequence, 0, 0 };

        if (syscall2(SYS_IPC_RECV, CAP_SLOT_SOURCE, (u64)request) < 0 ||
            request[0] != PING_MAGIC || request[1] != sequence) {
            debug_puts("USER_IPC_TEST: FAIL\n");
            syscall1(SYS_THREAD_EXIT, 2);
        }
        if (syscall2(SYS_IPC_SEND, CAP_SLOT_SOURCE, (u64)reply) < 0) {
            debug_puts("USER_IPC_TEST: FAIL\n");
            syscall1(SYS_THREAD_EXIT, 3);
        }
    }
    debug_kv(done_label, (u64)syscall1(SYS_GET_CPU, 0));
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}

void user_main(u64 role)
{
    switch (role) {
    case 1:
        task_spinner();
        break;
    case 2:
        task_ping("[user] pair A pinger online cpu=",
                  "USER_IPC_TEST: PASS pair=A cpu=");
        break;
    case 3:
        task_pong("[user] pair A ponger online cpu=",
                  "[user] pair A ponger done cpu=");
        break;
    case 4:
        task_ping("[user] pair B pinger online cpu=",
                  "USER_IPC_TEST: PASS pair=B cpu=");
        break;
    case 5:
        task_pong("[user] pair B ponger online cpu=",
                  "[user] pair B ponger done cpu=");
        break;
    default:
        break;
    }
    syscall1(SYS_THREAD_EXIT, 0xff);
    for (;;) {
    }
}
