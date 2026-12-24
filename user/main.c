typedef unsigned long long u64;
typedef long long s64;

#define SYS_IPC_SEND 3
#define SYS_IPC_RECV 4
#define SYS_THREAD_EXIT 5
#define SYS_CAP_REVOKE 7
#define SYS_GET_CPU 8
#define SYS_ENDPOINT_CREATE 11
#define SYS_CAP_GRANT 12
#define SYS_THREAD_SPAWN 13
#define SYS_THREAD_START 14
#define SYS_THREAD_WAIT 15
#define SYS_CONSOLE_WRITE 16

#define CAP_RIGHT_SEND 1ULL
#define CAP_RIGHT_RECV 2ULL
#define CAP_RIGHT_CONSOLE 4ULL
#define IPC_WORDS 32

#define CAP_SLOT_CONSOLE_DEV 15
#define SLOT_SERVICE 1
#define SLOT_CONSOLE_LOG 2
#define SLOT_BLOCK_CLIENT 3
#define SLOT_CONSOLE_DEV 1

#define KERR_PERM (-2LL)

#define CONSOLE_LOG 1ULL
#define CONSOLE_QUIT 2ULL

#define BLK_READ 1ULL
#define BLK_WRITE 2ULL
#define BLK_QUIT 3ULL

#define FS_CREATE 1ULL
#define FS_WRITE 2ULL
#define FS_READ 3ULL
#define FS_QUIT 4ULL

#define BAD_STATUS ((u64)-1)
#define BUSY_ITERATIONS 2000000ULL

struct fs_inode {
    u64 used;
    u64 sector;
    u64 size;
};

static u64 block_disk[8][16];
static struct fs_inode fs_inodes[4];
static u64 fs_next_sector = 1;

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

static void zero_words(u64 *words)
{
    for (u64 i = 0; i < IPC_WORDS; i++) {
        words[i] = 0;
    }
}

static s64 console_log_send(u64 slot, const char *text, u64 length)
{
    u64 message[IPC_WORDS];
    char *payload;

    if (length > 200) {
        length = 200;
    }
    zero_words(message);
    message[0] = CONSOLE_LOG;
    message[1] = length;
    payload = (char *)&message[2];
    for (u64 i = 0; i < length; i++) {
        payload[i] = text[i];
    }
    return syscall2(SYS_IPC_SEND, slot, (u64)message);
}

static void console_log_puts(u64 slot, const char *text)
{
    console_log_send(slot, text, string_length(text));
}

static void console_log_kv(u64 slot, const char *label, u64 value)
{
    char buffer[180];
    char digits[24];
    u64 position = 0;
    u64 count = 0;

    while (label[position] != '\0' && position < 150) {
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
    console_log_send(slot, buffer, position);
}

static void console_direct_write(u64 slot, const char *text, u64 length)
{
    syscall3(SYS_CONSOLE_WRITE, slot, (u64)text, length);
}

static void console_direct_puts(u64 slot, const char *text)
{
    console_direct_write(slot, text, string_length(text));
}

static void console_service_main(u64 arg)
{
    u64 message[IPC_WORDS];

    (void)arg;
    console_direct_puts(SLOT_CONSOLE_DEV, "CONSOLE_SERVICE: READY\n");
    for (;;) {
        zero_words(message);
        if (syscall2(SYS_IPC_RECV, SLOT_CONSOLE_LOG, (u64)message) < 0) {
            break;
        }
        if (message[0] == CONSOLE_QUIT) {
            break;
        }
        if (message[0] == CONSOLE_LOG && message[1] <= 200) {
            console_direct_write(SLOT_CONSOLE_DEV, (const char *)&message[2],
                                 message[1]);
        }
    }
    console_direct_puts(SLOT_CONSOLE_DEV, "[console] service stopped\n");
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}

static s64 block_rpc(u64 slot, u64 *request, u64 *reply)
{
    zero_words(reply);
    if (syscall2(SYS_IPC_SEND, slot, (u64)request) < 0) {
        return -1;
    }
    if (syscall2(SYS_IPC_RECV, slot, (u64)reply) < 0) {
        return -1;
    }
    return 0;
}

static void block_service_main(u64 arg)
{
    u64 request[IPC_WORDS];
    u64 reply[IPC_WORDS];

    (void)arg;
    console_log_puts(SLOT_CONSOLE_LOG, "[block] service online\n");
    for (;;) {
        zero_words(request);
        if (syscall2(SYS_IPC_RECV, SLOT_SERVICE, (u64)request) < 0) {
            break;
        }
        if (request[0] == BLK_QUIT) {
            console_log_puts(SLOT_CONSOLE_LOG, "[block] service stopped\n");
            break;
        }

        zero_words(reply);
        reply[0] = request[0];
        reply[1] = request[1];
        reply[2] = BAD_STATUS;
        if (request[1] < 8 && request[0] == BLK_READ) {
            for (u64 i = 0; i < 16; i++) {
                reply[8 + i] = block_disk[request[1]][i];
            }
            reply[2] = 0;
        } else if (request[1] < 8 && request[0] == BLK_WRITE) {
            for (u64 i = 0; i < 16; i++) {
                block_disk[request[1]][i] = request[8 + i];
            }
            reply[2] = 0;
        }
        syscall2(SYS_IPC_SEND, SLOT_SERVICE, (u64)reply);
    }
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}

static s64 fs_rpc(u64 slot, u64 *request, u64 *reply)
{
    zero_words(reply);
    if (syscall2(SYS_IPC_SEND, slot, (u64)request) < 0) {
        return -1;
    }
    if (syscall2(SYS_IPC_RECV, slot, (u64)reply) < 0) {
        return -1;
    }
    return 0;
}

static void fs_service_main(u64 arg)
{
    u64 request[IPC_WORDS];
    u64 reply[IPC_WORDS];
    u64 block_request[IPC_WORDS];
    u64 block_reply[IPC_WORDS];

    (void)arg;
    console_log_puts(SLOT_CONSOLE_LOG, "[fs] service online\n");
    for (;;) {
        u64 id;

        zero_words(request);
        if (syscall2(SYS_IPC_RECV, SLOT_SERVICE, (u64)request) < 0) {
            break;
        }
        if (request[0] == FS_QUIT) {
            console_log_puts(SLOT_CONSOLE_LOG, "[fs] service stopped\n");
            break;
        }

        zero_words(reply);
        reply[0] = request[0];
        reply[1] = request[1];
        reply[2] = BAD_STATUS;
        id = request[1];

        if (request[0] == FS_CREATE) {
            if (id < 4 && fs_inodes[id].used == 0 && fs_next_sector < 8) {
                fs_inodes[id].used = 1;
                fs_inodes[id].sector = fs_next_sector++;
                fs_inodes[id].size = 0;
                reply[2] = 0;
            }
        } else if (request[0] == FS_WRITE) {
            u64 size = request[2];

            if (id < 4 && fs_inodes[id].used != 0 && size <= 128) {
                zero_words(block_request);
                block_request[0] = BLK_WRITE;
                block_request[1] = fs_inodes[id].sector;
                for (u64 i = 0; i < 16; i++) {
                    block_request[8 + i] = request[8 + i];
                }
                if (block_rpc(SLOT_BLOCK_CLIENT, block_request, block_reply) == 0 &&
                    block_reply[2] == 0) {
                    fs_inodes[id].size = size;
                    reply[2] = 0;
                }
            }
        } else if (request[0] == FS_READ) {
            if (id < 4 && fs_inodes[id].used != 0) {
                zero_words(block_request);
                block_request[0] = BLK_READ;
                block_request[1] = fs_inodes[id].sector;
                if (block_rpc(SLOT_BLOCK_CLIENT, block_request, block_reply) == 0 &&
                    block_reply[2] == 0) {
                    for (u64 i = 0; i < 16; i++) {
                        reply[8 + i] = block_reply[8 + i];
                    }
                    reply[3] = fs_inodes[id].size;
                    reply[2] = 0;
                }
            }
        }
        syscall2(SYS_IPC_SEND, SLOT_SERVICE, (u64)reply);
    }
    syscall1(SYS_THREAD_EXIT, 0);
    for (;;) {
    }
}

static void fs_client_main(u64 arg)
{
    u64 ok = 1;
    u64 request[IPC_WORDS];
    u64 reply[IPC_WORDS];

    (void)arg;
    console_log_puts(SLOT_CONSOLE_LOG, "[fs-client] online\n");
    if (syscall3(SYS_CONSOLE_WRITE, SLOT_CONSOLE_LOG, (u64)"x", 1) != KERR_PERM) {
        ok = 0;
    }

    zero_words(request);
    request[0] = FS_CREATE;
    request[1] = 1;
    if (fs_rpc(SLOT_SERVICE, request, reply) != 0 || reply[2] != 0) {
        ok = 0;
    }

    zero_words(request);
    request[0] = FS_WRITE;
    request[1] = 1;
    request[2] = 128;
    for (u64 i = 0; i < 16; i++) {
        request[8 + i] = 0x1111000000000000ULL + i * 0x0102030405060708ULL;
    }
    if (fs_rpc(SLOT_SERVICE, request, reply) != 0 || reply[2] != 0) {
        ok = 0;
    }

    zero_words(request);
    request[0] = FS_READ;
    request[1] = 1;
    if (fs_rpc(SLOT_SERVICE, request, reply) != 0 || reply[2] != 0 ||
        reply[3] != 128) {
        ok = 0;
    } else {
        for (u64 i = 0; i < 16; i++) {
            u64 expected =
                0x1111000000000000ULL + i * 0x0102030405060708ULL;
            if (reply[8 + i] != expected) {
                ok = 0;
            }
        }
    }
    if (ok) {
        console_log_puts(SLOT_CONSOLE_LOG,
                         "[fs-client] file 1 readback verified (128 bytes)\n");
    }

    zero_words(request);
    request[0] = FS_CREATE;
    request[1] = 2;
    if (fs_rpc(SLOT_SERVICE, request, reply) != 0 || reply[2] != 0) {
        ok = 0;
    }

    zero_words(request);
    request[0] = FS_WRITE;
    request[1] = 2;
    request[2] = 64;
    for (u64 i = 0; i < 8; i++) {
        request[8 + i] = 0x2222000000000000ULL + i * 0x1020304050607080ULL;
    }
    if (fs_rpc(SLOT_SERVICE, request, reply) != 0 || reply[2] != 0) {
        ok = 0;
    }

    zero_words(request);
    request[0] = FS_READ;
    request[1] = 2;
    if (fs_rpc(SLOT_SERVICE, request, reply) != 0 || reply[2] != 0 ||
        reply[3] != 64) {
        ok = 0;
    } else {
        for (u64 i = 0; i < 8; i++) {
            u64 expected =
                0x2222000000000000ULL + i * 0x1020304050607080ULL;
            if (reply[8 + i] != expected) {
                ok = 0;
            }
        }
    }
    if (ok) {
        console_log_puts(SLOT_CONSOLE_LOG,
                         "[fs-client] file 2 readback verified (64 bytes)\n");
    }

    console_log_puts(SLOT_CONSOLE_LOG,
                     ok ? "FS_RPC_TEST: PASS\n" : "FS_RPC_TEST: FAIL\n");
    syscall1(SYS_THREAD_EXIT, ok ? 0 : 1);
    for (;;) {
    }
}

static void busy_worker_main(u64 arg)
{
    volatile u64 state = 0x9e3779b97f4a7c15ULL ^ arg;

    for (u64 i = 0; i < BUSY_ITERATIONS; i++) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    }
    console_log_kv(SLOT_CONSOLE_LOG, "[busy] worker done cpu=",
                   (u64)syscall1(SYS_GET_CPU, 0));
    syscall1(SYS_THREAD_EXIT, 0);
}

static s64 grant_cap(u64 tid, u64 source_slot, u64 dest_slot, u64 rights)
{
    return syscall5(SYS_CAP_GRANT, tid, source_slot, dest_slot, rights, 0);
}

static void init_main(void)
{
    u64 ok = 1;
    u64 status = 0;
    u64 message[IPC_WORDS];
    long console_ep;
    long block_ep;
    long fs_ep;
    long console_tid;
    long block_tid;
    long fs_tid;
    long client_tid;
    long busy_tids[3];

    console_ep = syscall0(SYS_ENDPOINT_CREATE);
    block_ep = syscall0(SYS_ENDPOINT_CREATE);
    fs_ep = syscall0(SYS_ENDPOINT_CREATE);
    if (console_ep < 0 || block_ep < 0 || fs_ep < 0) {
        console_direct_puts(CAP_SLOT_CONSOLE_DEV,
                            "USERSPACE_SERVICES_TEST: FAIL\n");
        syscall1(SYS_THREAD_EXIT, 1);
    }

    console_tid = syscall2(SYS_THREAD_SPAWN, (u64)console_service_main, 0);
    if (console_tid < 0 ||
        grant_cap((u64)console_tid, CAP_SLOT_CONSOLE_DEV, SLOT_CONSOLE_DEV,
                  CAP_RIGHT_CONSOLE) != 0 ||
        grant_cap((u64)console_tid, (u64)console_ep, SLOT_CONSOLE_LOG,
                  CAP_RIGHT_RECV) != 0 ||
        syscall1(SYS_THREAD_START, (u64)console_tid) != 0) {
        console_direct_puts(CAP_SLOT_CONSOLE_DEV,
                            "USERSPACE_SERVICES_TEST: FAIL\n");
        syscall1(SYS_THREAD_EXIT, 1);
    }
    console_log_puts((u64)console_ep, "[init] console endpoint ready\n");

    block_tid = syscall2(SYS_THREAD_SPAWN, (u64)block_service_main, 0);
    if (block_tid < 0 ||
        grant_cap((u64)block_tid, (u64)block_ep, SLOT_SERVICE,
                  CAP_RIGHT_SEND | CAP_RIGHT_RECV) != 0 ||
        grant_cap((u64)block_tid, (u64)console_ep, SLOT_CONSOLE_LOG,
                  CAP_RIGHT_SEND) != 0 ||
        syscall1(SYS_THREAD_START, (u64)block_tid) != 0) {
        ok = 0;
    }

    fs_tid = syscall2(SYS_THREAD_SPAWN, (u64)fs_service_main, 0);
    if (fs_tid < 0 ||
        grant_cap((u64)fs_tid, (u64)fs_ep, SLOT_SERVICE,
                  CAP_RIGHT_SEND | CAP_RIGHT_RECV) != 0 ||
        grant_cap((u64)fs_tid, (u64)console_ep, SLOT_CONSOLE_LOG,
                  CAP_RIGHT_SEND) != 0 ||
        grant_cap((u64)fs_tid, (u64)block_ep, SLOT_BLOCK_CLIENT,
                  CAP_RIGHT_SEND | CAP_RIGHT_RECV) != 0 ||
        syscall1(SYS_THREAD_START, (u64)fs_tid) != 0) {
        ok = 0;
    }

    for (u64 i = 0; i < 3; i++) {
        busy_tids[i] =
            syscall2(SYS_THREAD_SPAWN, (u64)busy_worker_main, i + 1);
        if (busy_tids[i] < 0 ||
            grant_cap((u64)busy_tids[i], (u64)console_ep, SLOT_CONSOLE_LOG,
                      CAP_RIGHT_SEND) != 0 ||
            syscall1(SYS_THREAD_START, (u64)busy_tids[i]) != 0) {
            ok = 0;
        }
    }

    client_tid = syscall2(SYS_THREAD_SPAWN, (u64)fs_client_main, 0);
    if (client_tid < 0 ||
        grant_cap((u64)client_tid, (u64)fs_ep, SLOT_SERVICE,
                  CAP_RIGHT_SEND | CAP_RIGHT_RECV) != 0 ||
        grant_cap((u64)client_tid, (u64)console_ep, SLOT_CONSOLE_LOG,
                  CAP_RIGHT_SEND) != 0 ||
        syscall1(SYS_THREAD_START, (u64)client_tid) != 0) {
        ok = 0;
    }
    console_log_puts((u64)console_ep,
                     "[init] started console, block, fs, client and 3 workers\n");

    if (client_tid > 0) {
        status = 0xffff;
        if (syscall2(SYS_THREAD_WAIT, (u64)client_tid, (u64)&status) != 0 ||
            status != 0) {
            ok = 0;
        }
    }
    for (u64 i = 0; i < 3; i++) {
        if (busy_tids[i] > 0) {
            status = 0xffff;
            if (syscall2(SYS_THREAD_WAIT, (u64)busy_tids[i],
                         (u64)&status) != 0 ||
                status != 0) {
                ok = 0;
            }
        }
    }

    zero_words(message);
    message[0] = FS_QUIT;
    if (syscall2(SYS_IPC_SEND, (u64)fs_ep, (u64)message) < 0 ||
        syscall2(SYS_THREAD_WAIT, (u64)fs_tid, (u64)&status) != 0) {
        ok = 0;
    }

    zero_words(message);
    message[0] = BLK_QUIT;
    if (syscall2(SYS_IPC_SEND, (u64)block_ep, (u64)message) < 0 ||
        syscall2(SYS_THREAD_WAIT, (u64)block_tid, (u64)&status) != 0) {
        ok = 0;
    }

    console_log_puts((u64)console_ep,
                     ok ? "USERSPACE_SERVICES_TEST: PASS\n"
                        : "USERSPACE_SERVICES_TEST: FAIL\n");

    zero_words(message);
    message[0] = CONSOLE_QUIT;
    if (syscall2(SYS_IPC_SEND, (u64)console_ep, (u64)message) < 0 ||
        syscall2(SYS_THREAD_WAIT, (u64)console_tid, (u64)&status) != 0) {
        ok = 0;
    }

    syscall1(SYS_CAP_REVOKE, (u64)console_ep);
    syscall1(SYS_CAP_REVOKE, (u64)block_ep);
    syscall1(SYS_CAP_REVOKE, (u64)fs_ep);
    syscall1(SYS_CAP_REVOKE, CAP_SLOT_CONSOLE_DEV);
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
