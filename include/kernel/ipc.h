#pragma once

#include <common/list.h>
#include <common/types.h>
#include <kernel/object.h>
#include <kernel/syscall.h>

#ifndef PAGE_SIZE
#define PAGE_SIZE 0x1000UL
#endif

struct thread;

struct ipc_message {
    u64 words[IPC_MSG_WORDS];
};

struct endpoint {
    struct kobject object;
    struct list_head send_waiters;
    struct list_head recv_waiters;
};

struct endpoint *endpoint_create(void);
long ipc_send(struct thread *sender, struct endpoint *endpoint,
              const struct ipc_message *message);
long ipc_recv(struct thread *receiver, struct endpoint *endpoint,
              struct ipc_message *out);
