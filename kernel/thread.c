#include <arch/arm64/system.h>
#include <common/atomic.h>
#include <common/kprintf.h>
#include <common/lock.h>
#include <common/macro.h>
#include <kernel/thread.h>
#include <kernel/timer.h>
#include <mm/kmalloc.h>
#include <mm/mm.h>

struct spin_lock scheduler_lock;
struct cpu_local cpu_locals[PLAT_CPU_NUM];

static struct list_head runqueue;
static u64 next_thread_id;
static volatile u32 scheduler_ready;
static volatile u64 preempt_count;

static u32 current_cpu_id(void)
{
    return (u32)(read_mpidr() & 0xff);
}

static void set_current_pointer(struct thread *thread)
{
    __asm__ volatile("msr tpidr_el1, %0" :: "r"((u64)thread) : "memory");
}

static void runqueue_push_locked(struct thread *thread)
{
    thread->state = THREAD_RUNNABLE;
    list_add_tail(&thread->run_node, &runqueue);
}

static struct thread *runqueue_pop_locked(void)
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
    spin_lock_init(&scheduler_lock);
    init_list_head(&runqueue);
    next_thread_id = 1;
    scheduler_ready = 0;
    preempt_count = 0;

    for (u32 cpu = 0; cpu < PLAT_CPU_NUM; cpu++) {
        struct thread *idle = kzalloc(sizeof(*idle));

        BUG_ON(idle == NULL);
        idle->id = cpu;
        idle->state = THREAD_RUNNING;
        init_list_head(&idle->run_node);
        init_list_head(&idle->wait_node);
        cpu_locals[cpu].current = NULL;
        cpu_locals[cpu].idle = idle;
        cpu_locals[cpu].next_heartbeat_tick = 0;
        cpu_locals[cpu].need_resched = false;
        cpu_locals[cpu].idle_logged = false;
        cpu_locals[cpu].cpu_id = cpu;
    }
}

struct thread *thread_create_user(u64 entry, u64 arg, struct aspace *aspace)
{
    struct thread *thread;
    void *kernel_stack;
    struct pt_regs *frame;
    u64 flags;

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

    thread->aspace = aspace;
    thread->kstack_base = (u64)kernel_stack;
    thread->kstack_top = (u64)kernel_stack + (PAGE_SIZE << 1);
    init_list_head(&thread->run_node);
    init_list_head(&thread->wait_node);

    frame = (struct pt_regs *)(thread->kstack_top - sizeof(struct pt_regs));
    frame->elr = entry;
    frame->sp = USER_STACK_TOP - 16;
    frame->x[0] = arg;
    frame->spsr = 0; /* EL0t, DAIF unmasked on eret */

    /*
     * The scheduler lock is held across every context switch. A brand-new
     * thread therefore enters through ret_to_user_unlock, which releases the
     * scheduler lock before restoring the initial user frame.
     */
    thread->context.x30 = (u64)ret_to_user_unlock;
    thread->context.sp = (u64)frame;
    dsb_ishst();

    flags = spin_lock_irqsave(&scheduler_lock);
    thread->id = next_thread_id++;
    thread->state = THREAD_RUNNABLE;
    list_add_tail(&thread->run_node, &runqueue);
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return thread;
}

void thread_grant_cap(struct thread *thread, unsigned int slot,
                      struct kobject *object, u32 rights)
{
    u64 flags;

    BUG_ON(thread == NULL || object == NULL || slot >= CAP_MAX_SLOTS);
    flags = spin_lock_irqsave(&scheduler_lock);
    thread->caps[slot].object = object;
    thread->caps[slot].rights = rights;
    spin_unlock_irqrestore(&scheduler_lock, flags);
}

long thread_cap_revoke(struct thread *thread, u64 slot)
{
    u64 flags;

    if (thread == NULL || slot >= CAP_MAX_SLOTS) {
        return KERR_INVAL;
    }
    flags = spin_lock_irqsave(&scheduler_lock);
    thread->caps[slot].object = NULL;
    thread->caps[slot].rights = 0;
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return 0;
}

void thread_make_runnable_locked(struct thread *thread)
{
    if (thread->state != THREAD_BLOCKED) {
        return;
    }
    runqueue_push_locked(thread);
}

/*
 * Called with scheduler_lock held and interrupts disabled. When an existing
 * thread resumes, it returns here on its saved stack, releases the lock and
 * restores its own saved IRQ flags. A new thread releases the lock in
 * ret_to_user_unlock before eret.
 */
void schedule_locked(u64 flags)
{
    u32 cpu = current_cpu_id();
    struct cpu_local *local = &cpu_locals[cpu];
    struct thread *prev = local->current;
    struct thread *next = runqueue_pop_locked();

    local->need_resched = false;
    if (next != NULL) {
        next->state = THREAD_RUNNING;
        local->current = next;
        aspace_switch(next->aspace);
        set_current_pointer(next);
        cpu_switch_to(&prev->context, &next->context);
    } else {
        local->current = local->idle;
        set_current_pointer(local->idle);
        cpu_switch_to(&prev->context, &local->idle->context);
    }

    spin_lock_release(&scheduler_lock);
    arch_irq_restore(flags);
}

static void scheduler_idle_loop(u32 cpu)
{
    struct cpu_local *local = &cpu_locals[cpu];

    for (;;) {
        u64 flags = spin_lock_irqsave(&scheduler_lock);
        struct thread *next;
        bool announce;

        local->need_resched = false;
        next = runqueue_pop_locked();
        if (next != NULL) {
            next->state = THREAD_RUNNING;
            local->current = next;
            aspace_switch(next->aspace);
            set_current_pointer(next);
            cpu_switch_to(&local->idle->context, &next->context);
            /* Idle context resumed: the incoming switch left the lock held. */
            spin_lock_release(&scheduler_lock);
            arch_irq_restore(flags);
            continue;
        }

        local->current = local->idle;
        set_current_pointer(local->idle);
        announce = !local->idle_logged;
        local->idle_logged = true;
        spin_lock_release(&scheduler_lock);
        arch_irq_restore(flags);
        arch_irq_enable();

        if (announce) {
            kinfo("microkernel: CPU%u entering idle loop\n", cpu);
        }
        if (timer_ticks() >= local->next_heartbeat_tick) {
            local->next_heartbeat_tick = timer_ticks() + TIMER_TICK_HZ * 3;
            kprintf("KERNEL_ALIVE ticks=%lu cpu=%u preempts=%lu online=0x%x\n",
                    timer_ticks(), cpu,
                    atomic_load_acquire_u64(&preempt_count),
                    atomic_load_acquire_u32(&online_mask));
        }
        wfi();
    }
}

void scheduler_cpu_start(u64 cpu)
{
    u64 flags;

    if (cpu == 0 || cpu >= PLAT_CPU_NUM) {
        arch_halt();
    }
    while (atomic_load_acquire_u32(&scheduler_ready) == 0) {
        wfe();
    }

    flags = spin_lock_irqsave(&scheduler_lock);
    cpu_locals[cpu].current = cpu_locals[cpu].idle;
    cpu_locals[cpu].need_resched = false;
    set_current_pointer(cpu_locals[cpu].idle);
    spin_lock_release(&scheduler_lock);
    arch_irq_restore(flags);
    scheduler_idle_loop((u32)cpu);
}

void scheduler_start(void)
{
    u64 flags;

    arch_irq_disable();
    flags = spin_lock_irqsave(&scheduler_lock);
    cpu_locals[0].current = cpu_locals[0].idle;
    set_current_pointer(cpu_locals[0].idle);
    atomic_store_release_u32(&scheduler_ready, 1);
    dsb_ishst();
    sev();
    spin_lock_release(&scheduler_lock);
    arch_irq_restore(flags);
    scheduler_idle_loop(0);
}

void thread_yield(void)
{
    struct thread *thread = thread_current();
    struct cpu_local *local = &cpu_locals[current_cpu_id()];
    u64 flags;

    if (thread == NULL) {
        return;
    }
    flags = spin_lock_irqsave(&scheduler_lock);
    if (thread == local->idle || list_empty(&runqueue)) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return;
    }
    runqueue_push_locked(thread);
    schedule_locked(flags);
}

void thread_exit(void)
{
    u64 flags = spin_lock_irqsave(&scheduler_lock);
    struct thread *thread = thread_current();

    if (thread != NULL) {
        thread->state = THREAD_ZOMBIE;
    }
    schedule_locked(flags);
    __builtin_unreachable();
}

void scheduler_timer_tick(u32 cpu)
{
    if (cpu < PLAT_CPU_NUM) {
        cpu_locals[cpu].need_resched = true;
    }
}

void scheduler_preempt_from_irq(void)
{
    u32 cpu = current_cpu_id();
    struct cpu_local *local = &cpu_locals[cpu];
    struct thread *current = thread_current();
    u64 flags;

    if (current == NULL || current == local->idle || !local->need_resched) {
        return;
    }

    flags = spin_lock_irqsave(&scheduler_lock);
    local->need_resched = false;
    if (thread_current() != current || current->state != THREAD_RUNNING ||
        list_empty(&runqueue)) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return;
    }
    runqueue_push_locked(current);
    atomic_fetch_add_u64(&preempt_count, 1);
    schedule_locked(flags);
}
