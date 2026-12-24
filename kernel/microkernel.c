#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/aspace.h>
#include <kernel/ipc.h>
#include <kernel/microkernel.h>
#include <kernel/object.h>
#include <kernel/thread.h>

#define USER_TASK_COUNT 5

extern const u8 user_image_start[];
extern const u8 user_image_end[];

void microkernel_start(void)
{
    struct endpoint *endpoint_a;
    struct endpoint *endpoint_b;
    struct aspace *spaces[USER_TASK_COUNT] = { NULL };
    struct thread *threads[USER_TASK_COUNT] = { NULL };
    size_t image_size = (size_t)(user_image_end - user_image_start);
    u64 flags;

    endpoint_a = endpoint_create();
    endpoint_b = endpoint_create();
    BUG_ON(endpoint_a == NULL || endpoint_b == NULL);

    for (unsigned int i = 0; i < USER_TASK_COUNT; i++) {
        if (aspace_create_user(&spaces[i], user_image_start, image_size) != 0) {
            panic("failed to create user address space %u", i);
        }
        threads[i] = thread_create_user(USER_IMAGE_BASE, (u64)i + 1, spaces[i]);
        BUG_ON(threads[i] == NULL);
    }

    thread_grant_cap(threads[1], 1, &endpoint_a->object,
                     CAP_RIGHT_SEND | CAP_RIGHT_RECV);
    thread_grant_cap(threads[2], 1, &endpoint_a->object,
                     CAP_RIGHT_SEND | CAP_RIGHT_RECV);
    thread_grant_cap(threads[3], 1, &endpoint_b->object,
                     CAP_RIGHT_SEND | CAP_RIGHT_RECV);
    thread_grant_cap(threads[4], 1, &endpoint_b->object,
                     CAP_RIGHT_SEND | CAP_RIGHT_RECV);

    /* Drop the creator's temporary references; capability slots own them now. */
    flags = spin_lock_irqsave(&scheduler_lock);
    kobject_put(&endpoint_a->object);
    kobject_put(&endpoint_b->object);
    spin_unlock_irqrestore(&scheduler_lock, flags);

    kinfo("microkernel: 2 endpoints, %u user threads, entering EL0 scheduler\n",
          (u32)USER_TASK_COUNT);
    scheduler_start();
    panic("scheduler returned to bootstrap");
}
