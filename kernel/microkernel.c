#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/aspace.h>
#include <kernel/microkernel.h>
#include <kernel/thread.h>
#include <mm/kmalloc.h>

extern const u8 user_image_start[];
extern const u8 user_image_end[];

void microkernel_start(void)
{
    struct aspace *init_aspace = NULL;
    struct thread *init_thread;
    struct console_object *console;
    u64 flags;
    size_t image_size = (size_t)(user_image_end - user_image_start);

    if (aspace_create_from_elf(&init_aspace, user_image_start, image_size) != 0) {
        panic("failed to load ELF64 init image");
    }
    init_thread = thread_create_user(init_aspace->entry, 0, init_aspace);
    BUG_ON(init_thread == NULL);

    console = kzalloc(sizeof(*console));
    BUG_ON(console == NULL);
    kobject_init(&console->object, KOBJ_CONSOLE);
    thread_grant_cap(init_thread, 15, &console->object, CAP_RIGHT_CONSOLE);
    flags = spin_lock_irqsave(&scheduler_lock);
    kobject_put(&console->object);
    spin_unlock_irqrestore(&scheduler_lock, flags);

    kinfo("microkernel: ELF64 init loaded at entry 0x%lx, tid=%lu\n",
          init_aspace->entry, init_thread->id);
    kinfo("microkernel: delegated console capability to EL0 init\n");

    scheduler_start();
    panic("scheduler returned to bootstrap");
}
