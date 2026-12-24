#include <common/list.h>
#include <common/macro.h>
#include <kernel/ipc.h>
#include <kernel/thread.h>
#include <mm/kmalloc.h>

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

    sender->ipc_message = *message;
    receiver = wait_queue_pop(&endpoint->recv_waiters);
    if (receiver != NULL) {
        receiver->ipc_message = *message;
        thread_make_runnable(receiver);
        return 0;
    }

    sender->state = THREAD_BLOCKED;
    list_add_tail(&sender->wait_node, &endpoint->send_waiters);
    schedule();
    return 0;
}

long ipc_recv(struct thread *receiver, struct endpoint *endpoint,
              struct ipc_message *out)
{
    struct thread *sender;

    sender = wait_queue_pop(&endpoint->send_waiters);
    if (sender != NULL) {
        *out = sender->ipc_message;
        thread_make_runnable(sender);
        return 0;
    }

    receiver->state = THREAD_BLOCKED;
    list_add_tail(&receiver->wait_node, &endpoint->recv_waiters);
    schedule();
    *out = receiver->ipc_message;
    return 0;
}
