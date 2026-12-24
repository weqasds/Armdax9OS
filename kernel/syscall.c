#include <arch/arm64/system.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/aspace.h>
#include <kernel/ipc.h>
#include <kernel/irq.h>
#include <kernel/object.h>
#include <kernel/syscall.h>
#include <kernel/thread.h>
#include <kernel/timer.h>
#include <mm/kmalloc.h>

static struct endpoint *resolve_endpoint(struct thread *thread, u64 slot,
                                         u32 required_rights)
{
    struct capability *cap;

    if (thread == NULL || slot >= CAP_MAX_SLOTS) {
        return NULL;
    }
    cap = &thread->caps[slot];
    if (cap->object == NULL || cap->object->type != KOBJ_ENDPOINT) {
        return NULL;
    }
    if ((cap->rights & required_rights) != required_rights) {
        return NULL;
    }
    return (struct endpoint *)cap->object;
}

long do_syscall(struct pt_regs *regs)
{
    struct thread *thread = thread_current();

    if (thread == NULL) {
        return KERR_INVAL;
    }

    switch (regs->x[8]) {
    case SYS_YIELD:
        thread_yield();
        return 0;
    case SYS_CAP_REVOKE:
        return thread_cap_revoke(thread, regs->x[0]);
    case SYS_CAP_COPY:
        return thread_cap_copy(thread, regs->x[0], regs->x[1], regs->x[2]);
    case SYS_IPC_SEND: {
        struct ipc_message message;
        struct endpoint *endpoint =
            resolve_endpoint(thread, regs->x[0], CAP_RIGHT_SEND);

        if (endpoint == NULL) {
            return KERR_PERM;
        }
        if (copy_from_user(thread->aspace, &message, regs->x[1],
                           sizeof(message)) != 0) {
            return KERR_EFAULT;
        }
        return ipc_send(thread, endpoint, &message);
    }
    case SYS_IPC_RECV: {
        struct ipc_message message;
        struct endpoint *endpoint =
            resolve_endpoint(thread, regs->x[0], CAP_RIGHT_RECV);
        long result;

        if (endpoint == NULL) {
            return KERR_PERM;
        }
        result = ipc_recv(thread, endpoint, &message);
        if (result < 0) {
            return result;
        }
        if (copy_to_user(thread->aspace, regs->x[1], &message,
                         sizeof(message)) != 0) {
            return KERR_EFAULT;
        }
        return 0;
    }
    case SYS_THREAD_EXIT:
        thread_exit(regs->x[0]);
        return 0;
    case SYS_GET_TICKS:
        return (long)timer_ticks();
    case SYS_GET_CPU:
        return (long)(read_mpidr() & 0xff);
    case SYS_ENDPOINT_CREATE:
        return thread_endpoint_create(thread);
    case SYS_CAP_GRANT:
        return thread_cap_grant(thread, regs->x[0], regs->x[1],
                                regs->x[2], regs->x[3]);
    case SYS_THREAD_SPAWN:
        return thread_spawn_user(regs->x[0], regs->x[1]);
    case SYS_THREAD_START:
        return thread_start_user(thread, regs->x[0]);
    case SYS_THREAD_WAIT: {
        u64 exit_code = 0;
        long result = thread_wait_user(thread, regs->x[0], &exit_code);

        if (result < 0) {
            return result;
        }
        if (regs->x[1] != 0 &&
            copy_to_user(thread->aspace, regs->x[1], &exit_code,
                         sizeof(exit_code)) != 0) {
            return KERR_EFAULT;
        }
        return 0;
    }
    case SYS_CONSOLE_WRITE: {
        struct capability *cap;
        char buffer[256];
        u64 slot = regs->x[0];
        u64 length = regs->x[2];

        if (slot >= CAP_MAX_SLOTS) {
            return KERR_INVAL;
        }
        cap = &thread->caps[slot];
        if (cap->object == NULL || cap->object->type != KOBJ_CONSOLE ||
            (cap->rights & CAP_RIGHT_CONSOLE) == 0) {
            return KERR_PERM;
        }
        if (length > sizeof(buffer)) {
            return KERR_INVAL;
        }
        if (copy_from_user(thread->aspace, buffer, regs->x[1],
                           (size_t)length) != 0) {
            return KERR_EFAULT;
        }
        console_write(buffer, (size_t)length);
        return 0;
    }
    default:
        return KERR_NOSYS;
    }
}
