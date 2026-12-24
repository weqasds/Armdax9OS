#include <common/atomic.h>
#include <common/list.h>
#include <common/lock.h>
#include <common/macro.h>
#include <kernel/ipc.h>
#include <kernel/thread.h>
#include <mm/kmalloc.h>

static volatile u64 kobject_destroyed;

void kobject_get(struct kobject *object)
{
    BUG_ON(object == NULL || object->refcount == 0);
    object->refcount++;
}

void kobject_put(struct kobject *object)
{
    BUG_ON(object == NULL || object->refcount == 0);
    object->refcount--;
    if (object->refcount != 0) {
        return;
    }

    switch (object->type) {
    case KOBJ_ENDPOINT: {
        struct endpoint *endpoint = (struct endpoint *)object;

        BUG_ON(!list_empty(&endpoint->send_waiters));
        BUG_ON(!list_empty(&endpoint->recv_waiters));
        kfree(endpoint);
        atomic_fetch_add_u64(&kobject_destroyed, 1);
        break;
    }
    case KOBJ_CONSOLE:
        kfree(object);
        atomic_fetch_add_u64(&kobject_destroyed, 1);
        break;
    default:
        BUG("cannot destroy kobject type %u", (u32)object->type);
    }
}

u64 kobject_destroyed_count(void)
{
    return atomic_load_acquire_u64(&kobject_destroyed);
}

struct endpoint *endpoint_create(void)
{
    struct endpoint *endpoint = kzalloc(sizeof(*endpoint));

    if (endpoint == NULL) {
        return NULL;
    }
    kobject_init(&endpoint->object, KOBJ_ENDPOINT);
    init_list_head(&endpoint->send_waiters);
    init_list_head(&endpoint->recv_waiters);
    return endpoint;
}

static struct thread *wait_queue_pop(struct list_head *queue)
{
    struct thread *thread;

    if (list_empty(queue)) {
        return NULL;
    }
    thread = list_first_entry(queue, struct thread, wait_node);
    list_del_init(&thread->wait_node);
    return thread;
}

long ipc_send(struct thread *sender, struct endpoint *endpoint,
              const struct ipc_message *message)
{
    struct thread *receiver;
    u64 flags = spin_lock_irqsave(&scheduler_lock);

    sender->ipc_message = *message;
    receiver = wait_queue_pop(&endpoint->recv_waiters);
    if (receiver != NULL) {
        receiver->ipc_message = *message;
        thread_make_runnable_locked(receiver);
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return 0;
    }

    sender->state = THREAD_BLOCKED;
    list_add_tail(&sender->wait_node, &endpoint->send_waiters);
    schedule_locked(flags);
    return 0;
}

long ipc_recv(struct thread *receiver, struct endpoint *endpoint,
              struct ipc_message *out)
{
    struct thread *sender;
    u64 flags = spin_lock_irqsave(&scheduler_lock);

    sender = wait_queue_pop(&endpoint->send_waiters);
    if (sender != NULL) {
        *out = sender->ipc_message;
        thread_make_runnable_locked(sender);
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return 0;
    }

    receiver->state = THREAD_BLOCKED;
    list_add_tail(&receiver->wait_node, &endpoint->recv_waiters);
    schedule_locked(flags);
    *out = receiver->ipc_message;
    return 0;
}
