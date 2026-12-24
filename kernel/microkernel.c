#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/aspace.h>
#include <kernel/ipc.h>
#include <kernel/microkernel.h>
#include <kernel/object.h>
#include <kernel/thread.h>

extern const u8 user_image_start[];
extern const u8 user_image_end[];

void microkernel_start(void)
{
    struct endpoint *endpoint;
    struct aspace *aspace_a = NULL;
    struct aspace *aspace_b = NULL;
    struct thread *pinger;
    struct thread *ponger;
    size_t image_size = (size_t)(user_image_end - user_image_start);

    scheduler_init();
    endpoint = endpoint_create();
    BUG_ON(endpoint == NULL);

    if (aspace_create_user(&aspace_a, user_image_start, image_size) != 0 ||
        aspace_create_user(&aspace_b, user_image_start, image_size) != 0) {
        panic("failed to create user address spaces");
    }

    pinger = thread_create_user(USER_IMAGE_BASE, 1, aspace_a);
    ponger = thread_create_user(USER_IMAGE_BASE, 2, aspace_b);
    BUG_ON(pinger == NULL || ponger == NULL);

    thread_grant_cap(pinger, 1, &endpoint->object,
                     CAP_RIGHT_SEND | CAP_RIGHT_RECV);
    thread_grant_cap(ponger, 1, &endpoint->object,
                     CAP_RIGHT_SEND | CAP_RIGHT_RECV);

    kinfo("microkernel: endpoint cap slot 1, user threads %lu and %lu\n",
          pinger->id, ponger->id);
    kinfo("microkernel: entering EL0 scheduler\n");

    scheduler_start();
    panic("scheduler returned to bootstrap");
}
