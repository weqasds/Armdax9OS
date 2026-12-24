#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/aspace.h>
#include <kernel/microkernel.h>
#include <kernel/thread.h>

extern const u8 user_image_start[];
extern const u8 user_image_end[];

void microkernel_start(void)
{
    struct aspace *init_aspace = NULL;
    struct thread *init_thread;
    size_t image_size = (size_t)(user_image_end - user_image_start);

    if (aspace_create_from_elf(&init_aspace, user_image_start, image_size) != 0) {
        panic("failed to load ELF64 init image");
    }
    {
        paddr_t pa = aspace_translate(init_aspace, 0x20001000UL);
        u64 *words = (u64 *)phys_to_virt(pa);

        kprintf("[DBG] user rodata page pa=0x%lx words=%016lx %016lx %016lx %016lx\n",
                pa, words[0], words[1], words[2], words[9]);
    }
    init_thread = thread_create_user(init_aspace->entry, 0, init_aspace);
    BUG_ON(init_thread == NULL);

    kinfo("microkernel: ELF64 init loaded at entry 0x%lx, tid=%lu\n",
          init_aspace->entry, init_thread->id);
    kinfo("microkernel: no kernel-created endpoints; entering EL0 scheduler\n");

    scheduler_start();
    panic("scheduler returned to bootstrap");
}
