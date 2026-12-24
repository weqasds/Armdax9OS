#include <arch/arm64/system.h>
#include <common/atomic.h>
#include <common/kprintf.h>
#include <common/macro.h>
#include <kernel/thread.h>
#include <kernel/timer.h>
#include <mm/kmalloc.h>
#include <mm/mm.h>

static struct list_head runqueue;
static u64 next_thread_id;
static u64 next_heartbeat_tick;
static bool idle_logged;
static struct cpu_context bootstrap_context;

static void runqueue_push(struct thread *thread)
{
    thread->state = THREAD_RUNNABLE;
    list_add_tail(&thread->run_node, &runqueue);
}

static struct thread *runqueue_pop(void)
{
    struct thread *thread;

    if (list_empty(&runqueue)) {
        return NULL;
    }
    thread = list_first_entry(&runqueue, struct thread, run_node);
    list_del_init(&thread->run_node);
    return thread;
}

void scheduler_init(void)
{
    init_list_head(&runqueue);
    next_thread_id = 1;
    next_heartbeat_tick = 0;
    idle_logged = false;
}

struct thread *thread_create_user(u64 entry, u64 arg, struct aspace *aspace)
{
    struct thread *thread;
    void *kernel_stack;
    struct pt_regs *frame;

    thread = kzalloc(sizeof(*thread));
    if (thread == NULL) {
        return NULL;
    }
    kernel_stack = alloc_pages(1); /* 8 KiB contiguous kernel stack */
    if (kernel_stack == NULL) {
        kfree(thread);
        return NULL;
    }
    memset(kernel_stack, 0, PAGE_SIZE << 1);

    thread->id = next_thread_id++;
    thread->aspace = aspace;
    thread->kstack_base = (u64)kernel_stack;
    thread->kstack_top = (u64)kernel_stack + (PAGE_SIZE << 1);
    init_list_head(&thread->run_node);
    init_list_head(&thread->wait_node);

    frame = (struct pt_regs *)(thread->kstack_top - sizeof(struct pt_regs));
    dsb_ishst();
    frame->elr = entry;
    frame->sp = USER_STACK_TOP - 16;
    frame->x[0] = arg;
    frame->spsr = 0; /* EL0t, DAIF unmasked on eret */

    thread->context.x30 = (u64)ret_to_user;
    thread->context.sp = (u64)frame;
    runqueue_push(thread);
    return thread;
}

void thread_grant_cap(struct thread *thread, unsigned int slot,
                      struct kobject *object, u32 rights)
{
    BUG_ON(thread == NULL || object == NULL || slot >= CAP_MAX_SLOTS);
    thread->caps[slot].object = object;
    thread->caps[slot].rights = rights;
}

void thread_make_runnable(struct thread *thread)
{
    if (thread->state != THREAD_BLOCKED) {
        return;
    }
    thread->state = THREAD_RUNNABLE;
    list_add_tail(&thread->run_node, &runqueue);
}

void thread_yield(void)
{
    struct thread *thread = thread_current();

    if (thread == NULL) {
        return;
    }
    thread->state = THREAD_RUNNABLE;
    list_add_tail(&thread->run_node, &runqueue);
    schedule();
}

void thread_exit(void)
{
    struct thread *thread = thread_current();

    if (thread != NULL) {
        thread->state = THREAD_ZOMBIE;
    }
    schedule();
    __builtin_unreachable();
}

void schedule(void)
{
    struct thread *prev = thread_current();

    for (;;) {
        struct thread *next = runqueue_pop();

        if (next != NULL) {
            arch_irq_disable();
            next->state = THREAD_RUNNING;
            aspace_switch(next->aspace);
            __asm__ volatile("msr tpidr_el1, %0" :: "r"((u64)next) : "memory");

            if (prev != NULL) {
                cpu_switch_to(&prev->context, &next->context);
            } else {
                cpu_switch_to(&bootstrap_context, &next->context);
            }
            return;
        }

        arch_irq_enable();
        if (!idle_logged) {
            kinfo("microkernel: no runnable threads, entering idle loop\n");
            idle_logged = true;
        }
        if (timer_ticks() >= next_heartbeat_tick) {
            next_heartbeat_tick = timer_ticks() + TIMER_TICK_HZ;
            kprintf("KERNEL_ALIVE ticks=%lu online=0x%x\n",
                    timer_ticks(), atomic_load_acquire_u32(&online_mask));
        }
        wfi();
    }
}

void scheduler_start(void)
{
    arch_irq_disable();
    __asm__ volatile("msr tpidr_el1, xzr" ::: "memory");
    schedule();
}
