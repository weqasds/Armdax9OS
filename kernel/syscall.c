#include <common/macro.h>
#include <drivers/uart.h>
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
    case SYS_DEBUG_PUTC:
        uart_putc((char)(regs->x[0] & 0xff));
        return 0;
    case SYS_YIELD:
        thread_yield();
        return 0;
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
        thread_exit();
        return 0;
    case SYS_GET_TICKS:
        return (long)timer_ticks();
    default:
        return KERR_NOSYS;
    }
}
