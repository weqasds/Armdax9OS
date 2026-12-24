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

static struct list_head zombie_list;
static struct list_head thread_list;
static u64 next_thread_id;
static volatile u32 scheduler_ready;
static volatile u64 preempt_count;
static volatile u64 reaped_total;
static volatile u64 ipi_count;

static u32 current_cpu_id(void)
{
    return (u32)(read_mpidr() & 0xff);
}

static void set_current_pointer(struct thread *thread)
{
    __asm__ volatile("msr tpidr_el1, %0" :: "r"((u64)thread) : "memory");
}

static void send_resched_ipi(u32 cpu)
{
    u64 address = (u64)phys_to_virt(RASPI3_LOCAL_MBOX_SET(cpu, 0));

    mmio_write32(address, 1U);
    dsb_ishst();
    atomic_fetch_add_u64(&ipi_count, 1);
}

static void wake_cpu_if_idle_locked(u32 cpu)
{
    if (cpu < PLAT_CPU_NUM && cpu_locals[cpu].idle_waiting) {
        send_resched_ipi(cpu);
    }
}

static void local_push_locked(struct thread *thread, u32 cpu)
{
    thread->state = THREAD_RUNNABLE;
    list_add_tail(&thread->run_node, &cpu_locals[cpu].runqueue);
    cpu_locals[cpu].nr_runnable++;
}

static struct thread *local_pop_locked(u32 cpu)
{
    struct thread *thread;

    if (list_empty(&cpu_locals[cpu].runqueue)) {
        return NULL;
    }
    thread = list_first_entry(&cpu_locals[cpu].runqueue, struct thread,
                              run_node);
    list_del_init(&thread->run_node);
    cpu_locals[cpu].nr_runnable--;
    return thread;
}

static u32 choose_cpu_locked(void)
{
    u32 best_cpu = 0;
    u32 best_load = 0xffffffffU;

    for (u32 cpu = 0; cpu < PLAT_CPU_NUM; cpu++) {
        struct cpu_local *local = &cpu_locals[cpu];
        u32 load = local->nr_runnable;

        if (local->current != NULL && local->current != local->idle) {
            load++;
        }
        if (load < best_load) {
            best_load = load;
            best_cpu = cpu;
        }
    }
    return best_cpu;
}

static void enqueue_new_thread_locked(struct thread *thread)
{
    u32 cpu = choose_cpu_locked();

    local_push_locked(thread, cpu);
    wake_cpu_if_idle_locked(cpu);
}

static struct thread *runqueue_pop_any_locked(u32 cpu)
{
    struct thread *thread = local_pop_locked(cpu);

    if (thread != NULL) {
        return thread;
    }
    for (u32 step = 1; step < PLAT_CPU_NUM; step++) {
        u32 other = (cpu + step) % PLAT_CPU_NUM;

        thread = local_pop_locked(other);
        if (thread != NULL) {
            return thread;
        }
    }
    return NULL;
}

/*
 * A yielding/preempted thread must not immediately pop itself ahead of other
 * runnable work. Ensure the local queue has another runnable thread first,
 * stealing one from any other CPU queue if necessary.
 */
static bool prepare_local_switch_locked(u32 cpu)
{
    struct thread *stolen;

    if (!list_empty(&cpu_locals[cpu].runqueue)) {
        return true;
    }
    for (u32 step = 1; step < PLAT_CPU_NUM; step++) {
        u32 other = (cpu + step) % PLAT_CPU_NUM;

        stolen = local_pop_locked(other);
        if (stolen != NULL) {
            local_push_locked(stolen, cpu);
            return true;
        }
    }
    return false;
}

static struct thread *find_thread_locked(u64 tid)
{
    struct list_head *pos;

    for (pos = thread_list.next; pos != &thread_list; pos = pos->next) {
        struct thread *thread = container_of(pos, struct thread, all_node);

        if (thread->id == tid) {
            return thread;
        }
    }
    return NULL;
}

static struct thread *find_child_locked(struct thread *parent, u64 tid)
{
    struct thread *thread = find_thread_locked(tid);

    if (thread == NULL || thread->parent != parent) {
        return NULL;
    }
    return thread;
}

static struct thread *thread_alloc(u64 entry, u64 arg, struct aspace *aspace)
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

    thread->aspace = aspace;
    thread->kstack_base = (u64)kernel_stack;
    thread->kstack_top = (u64)kernel_stack + (PAGE_SIZE << 1);
    init_list_head(&thread->run_node);
    init_list_head(&thread->wait_node);
    init_list_head(&thread->zombie_node);
    init_list_head(&thread->all_node);

    frame = (struct pt_regs *)(thread->kstack_top - sizeof(struct pt_regs));
    frame->elr = entry;
    frame->sp = USER_STACK_TOP - 16;
    frame->x[0] = arg;
    frame->spsr = 0; /* EL0t, DAIF unmasked on eret */

    thread->context.x30 = (u64)ret_to_user_unlock;
    thread->context.sp = (u64)frame;
    dsb_ishst();
    return thread;
}

static void thread_destroy_locked(struct thread *thread)
{
    struct list_head *pos;
    struct list_head *next;

    BUG_ON(thread == NULL);
    BUG_ON(thread_current() == thread);

    list_del_init(&thread->all_node);
    list_del_init(&thread->zombie_node);

    /*
     * A dying parent orphans its children. Already-exited orphans move to
     * the automatic reap list; live orphans become parentless and will be
     * reaped automatically when they eventually exit.
     */
    for (pos = thread_list.next; pos != &thread_list; pos = next) {
        struct thread *child;

        next = pos->next;
        child = container_of(pos, struct thread, all_node);
        if (child->parent == thread) {
            child->parent = NULL;
            if (child->state == THREAD_ZOMBIE &&
                list_empty(&child->zombie_node)) {
                list_add_tail(&child->zombie_node, &zombie_list);
            }
            if (child->join_waiter == thread) {
                child->join_waiter = NULL;
            }
        }
    }

    for (unsigned int i = 0; i < CAP_MAX_SLOTS; i++) {
        struct kobject *object = thread->caps[i].object;

        thread->caps[i].object = NULL;
        thread->caps[i].rights = 0;
        if (object != NULL) {
            kobject_put(object);
        }
    }
    if (thread->aspace != NULL) {
        aspace_destroy(thread->aspace);
        thread->aspace = NULL;
    }
    if (thread->kstack_base != 0) {
        free_pages((void *)thread->kstack_base, 1);
        thread->kstack_base = 0;
    }
    kfree(thread);
    atomic_fetch_add_u64(&reaped_total, 1);
}

/*
 * Called with scheduler_lock held while the current CPU is idle. A zombie is
 * placed on this list only from thread_exit() and can only be observed here
 * after its outgoing context switch completed while the lock was held, so its
 * kernel stack and address space are no longer in use.
 */
static u32 reap_zombies_locked(void)
{
    u32 reaped = 0;

    while (!list_empty(&zombie_list)) {
        struct thread *thread =
            list_first_entry(&zombie_list, struct thread, zombie_node);

        list_del_init(&thread->zombie_node);
        for (u32 cpu = 0; cpu < PLAT_CPU_NUM; cpu++) {
            BUG_ON(cpu_locals[cpu].current == thread);
        }
        thread_destroy_locked(thread);
        reaped++;
    }
    return reaped;
}

void scheduler_init(void)
{
    spin_lock_init(&scheduler_lock);
    init_list_head(&zombie_list);
    init_list_head(&thread_list);
    next_thread_id = 1;
    scheduler_ready = 0;
    preempt_count = 0;
    reaped_total = 0;
    ipi_count = 0;

    for (u32 cpu = 0; cpu < PLAT_CPU_NUM; cpu++) {
        struct thread *idle = kzalloc(sizeof(*idle));

        BUG_ON(idle == NULL);
        idle->id = cpu;
        idle->state = THREAD_RUNNING;
        init_list_head(&idle->run_node);
        init_list_head(&idle->wait_node);
        init_list_head(&idle->zombie_node);
        init_list_head(&idle->all_node);
        cpu_locals[cpu].current = NULL;
        cpu_locals[cpu].idle = idle;
        init_list_head(&cpu_locals[cpu].runqueue);
        cpu_locals[cpu].next_heartbeat_tick = 0;
        cpu_locals[cpu].nr_runnable = 0;
        cpu_locals[cpu].need_resched = false;
        cpu_locals[cpu].idle_waiting = false;
        cpu_locals[cpu].idle_logged = false;
        cpu_locals[cpu].cpu_id = cpu;
    }
}

struct thread *thread_create_user(u64 entry, u64 arg, struct aspace *aspace)
{
    struct thread *thread = thread_alloc(entry, arg, aspace);
    u64 flags;

    if (thread == NULL) {
        return NULL;
    }
    flags = spin_lock_irqsave(&scheduler_lock);
    thread->id = next_thread_id++;
    thread->parent = NULL;
    thread->join_waiter = NULL;
    thread->exit_code = 0;
    list_add_tail(&thread->all_node, &thread_list);
    enqueue_new_thread_locked(thread);
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return thread;
}

long thread_spawn_user(u64 entry, u64 arg)
{
    struct thread *parent = thread_current();
    struct aspace *child_aspace = NULL;
    struct thread *child;
    u64 flags;

    if (parent == NULL || parent == cpu_locals[current_cpu_id()].idle) {
        return KERR_INVAL;
    }
    if (aspace_clone_user(parent->aspace, &child_aspace) != 0) {
        return KERR_INVAL;
    }
    if (aspace_translate(child_aspace, entry) == 0) {
        aspace_destroy(child_aspace);
        return KERR_INVAL;
    }

    child = thread_alloc(entry, arg, child_aspace);
    if (child == NULL) {
        aspace_destroy(child_aspace);
        return KERR_INVAL;
    }

    flags = spin_lock_irqsave(&scheduler_lock);
    child->id = next_thread_id++;
    child->parent = parent;
    child->join_waiter = NULL;
    child->exit_code = 0;
    child->state = THREAD_SUSPENDED;
    list_add_tail(&child->all_node, &thread_list);
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return (long)child->id;
}

long thread_start_user(struct thread *parent, u64 tid)
{
    struct thread *child;
    u64 flags = spin_lock_irqsave(&scheduler_lock);

    child = find_child_locked(parent, tid);
    if (child == NULL || child->state != THREAD_SUSPENDED) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return KERR_INVAL;
    }
    enqueue_new_thread_locked(child);
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return 0;
}

long thread_wait_user(struct thread *parent, u64 tid, u64 *exit_code)
{
    for (;;) {
        u64 flags = spin_lock_irqsave(&scheduler_lock);
        struct thread *child = find_child_locked(parent, tid);

        if (child == NULL || child->state == THREAD_SUSPENDED) {
            spin_unlock_irqrestore(&scheduler_lock, flags);
            return KERR_INVAL;
        }
        if (child->state == THREAD_ZOMBIE) {
            *exit_code = child->exit_code;
            thread_destroy_locked(child);
            spin_unlock_irqrestore(&scheduler_lock, flags);
            return 0;
        }
        child->join_waiter = parent;
        parent->state = THREAD_BLOCKED;
        schedule_locked(flags);
    }
}

void thread_grant_cap(struct thread *thread, unsigned int slot,
                      struct kobject *object, u32 rights)
{
    struct kobject *old;
    u64 flags;

    BUG_ON(thread == NULL || object == NULL || slot >= CAP_MAX_SLOTS);
    flags = spin_lock_irqsave(&scheduler_lock);
    old = thread->caps[slot].object;
    thread->caps[slot].object = object;
    thread->caps[slot].rights = rights;
    kobject_get(object);
    if (old != NULL) {
        kobject_put(old);
    }
    spin_unlock_irqrestore(&scheduler_lock, flags);
}

long thread_cap_revoke(struct thread *thread, u64 slot)
{
    struct kobject *old;
    u64 flags;

    if (thread == NULL || slot >= CAP_MAX_SLOTS) {
        return KERR_INVAL;
    }
    flags = spin_lock_irqsave(&scheduler_lock);
    old = thread->caps[slot].object;
    thread->caps[slot].object = NULL;
    thread->caps[slot].rights = 0;
    if (old != NULL) {
        kobject_put(old);
    }
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return 0;
}

long thread_cap_copy(struct thread *thread, u64 dst_slot, u64 src_slot, u64 rights)
{
    struct capability *source;
    struct capability *destination;
    struct kobject *object;
    struct kobject *old;
    u32 source_rights;
    u64 flags;

    if (thread == NULL || dst_slot >= CAP_MAX_SLOTS ||
        src_slot >= CAP_MAX_SLOTS) {
        return KERR_INVAL;
    }

    flags = spin_lock_irqsave(&scheduler_lock);
    source = &thread->caps[src_slot];
    object = source->object;
    source_rights = source->rights;
    if (object == NULL) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return KERR_INVAL;
    }
    if ((rights & ~(u64)source_rights) != 0 || rights > 0xffffffffULL) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return KERR_PERM;
    }

    if (dst_slot == src_slot) {
        source->rights = (u32)rights;
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return 0;
    }

    destination = &thread->caps[dst_slot];
    old = destination->object;
    destination->object = object;
    destination->rights = (u32)rights;
    kobject_get(object);
    if (old != NULL) {
        kobject_put(old);
    }
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return 0;
}

long thread_cap_grant(struct thread *caller, u64 target_tid, u64 src_slot,
                      u64 dst_slot, u64 rights)
{
    struct thread *target;
    struct capability *source;
    struct capability *destination;
    struct kobject *object;
    struct kobject *old;
    u64 flags;

    if (caller == NULL || src_slot >= CAP_MAX_SLOTS ||
        dst_slot >= CAP_MAX_SLOTS) {
        return KERR_INVAL;
    }

    flags = spin_lock_irqsave(&scheduler_lock);
    target = find_child_locked(caller, target_tid);
    /*
     * Parent-scoped delegation is only allowed before the child starts.
     * Once running, a thread exclusively owns mutations of its own CSpace.
     */
    if (target == NULL || target->state != THREAD_SUSPENDED) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return KERR_INVAL;
    }
    source = &caller->caps[src_slot];
    object = source->object;
    if (object == NULL) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return KERR_INVAL;
    }
    if ((rights & ~(u64)source->rights) != 0 || rights > 0xffffffffULL) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return KERR_PERM;
    }
    destination = &target->caps[dst_slot];
    old = destination->object;
    destination->object = object;
    destination->rights = (u32)rights;
    kobject_get(object);
    if (old != NULL) {
        kobject_put(old);
    }
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return 0;
}

long thread_endpoint_create(struct thread *thread)
{
    struct endpoint *endpoint;
    u64 flags;
    long slot = KERR_INVAL;

    if (thread == NULL) {
        return KERR_INVAL;
    }
    endpoint = endpoint_create();
    if (endpoint == NULL) {
        return KERR_INVAL;
    }

    flags = spin_lock_irqsave(&scheduler_lock);
    for (unsigned int i = 0; i < CAP_MAX_SLOTS; i++) {
        if (thread->caps[i].object == NULL) {
            /* Transfer the creator reference from endpoint_create(). */
            thread->caps[i].object = &endpoint->object;
            thread->caps[i].rights = CAP_RIGHT_SEND | CAP_RIGHT_RECV;
            slot = (long)i;
            break;
        }
    }
    if (slot < 0) {
        kobject_put(&endpoint->object);
    }
    spin_unlock_irqrestore(&scheduler_lock, flags);
    return slot;
}

void thread_make_runnable_locked(struct thread *thread)
{
    if (thread->state != THREAD_BLOCKED) {
        return;
    }
    enqueue_new_thread_locked(thread);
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
    struct thread *next = runqueue_pop_any_locked(cpu);

    local->need_resched = false;
    if (next != NULL) {
        local->idle_waiting = false;
        next->state = THREAD_RUNNING;
        local->current = next;
        aspace_switch(next->aspace);
        set_current_pointer(next);
        cpu_switch_to(&prev->context, &next->context);
    } else {
        local->idle_waiting = true;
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
        u32 reaped;

        reaped = reap_zombies_locked();
        local->idle_waiting = false;
        local->need_resched = false;
        next = runqueue_pop_any_locked(cpu);
        if (next != NULL) {
            next->state = THREAD_RUNNING;
            local->current = next;
            aspace_switch(next->aspace);
            set_current_pointer(next);
            cpu_switch_to(&local->idle->context, &next->context);
            /* Idle context resumed: the incoming switch left the lock held. */
            spin_lock_release(&scheduler_lock);
            arch_irq_restore(flags);
            if (reaped != 0) {
                kinfo("microkernel: reaped %u zombie threads (total=%lu)\n",
                      reaped, atomic_load_acquire_u64(&reaped_total));
            }
            continue;
        }

        local->current = local->idle;
        local->idle_waiting = true;
        set_current_pointer(local->idle);
        announce = !local->idle_logged;
        local->idle_logged = true;
        spin_lock_release(&scheduler_lock);
        arch_irq_restore(flags);
        arch_irq_enable();

        if (reaped != 0) {
            kinfo("microkernel: reaped %u zombie threads (total=%lu)\n",
                  reaped, atomic_load_acquire_u64(&reaped_total));
        }
        if (announce) {
            kinfo("microkernel: CPU%u entering idle loop\n", cpu);
        }
        if (timer_ticks() >= local->next_heartbeat_tick) {
            local->next_heartbeat_tick = timer_ticks() + TIMER_TICK_HZ * 2;
            kprintf("KERNEL_ALIVE ticks=%lu cpu=%u preempts=%lu ipis=%lu "
                    "reaped=%lu kobjects=%lu online=0x%x\n",
                    timer_ticks(), cpu,
                    atomic_load_acquire_u64(&preempt_count),
                    atomic_load_acquire_u64(&ipi_count),
                    atomic_load_acquire_u64(&reaped_total),
                    kobject_destroyed_count(),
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
    cpu_locals[cpu].idle_waiting = false;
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
    cpu_locals[0].idle_waiting = false;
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
    if (thread == local->idle) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return;
    }
    local->idle_waiting = false;
    if (!prepare_local_switch_locked(local->cpu_id)) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return;
    }
    local_push_locked(thread, local->cpu_id);
    schedule_locked(flags);
}

void thread_exit(u64 status)
{
    u64 flags = spin_lock_irqsave(&scheduler_lock);
    struct thread *thread = thread_current();

    if (thread != NULL) {
        thread->exit_code = status;
        thread->state = THREAD_ZOMBIE;
        if (thread->parent != NULL) {
            if (thread->join_waiter != NULL) {
                struct thread *waiter = thread->join_waiter;

                thread->join_waiter = NULL;
                thread_make_runnable_locked(waiter);
            }
        } else {
            list_add_tail(&thread->zombie_node, &zombie_list);
        }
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
    if (thread_current() != current || current->state != THREAD_RUNNING) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return;
    }
    local->idle_waiting = false;
    if (!prepare_local_switch_locked(cpu)) {
        spin_unlock_irqrestore(&scheduler_lock, flags);
        return;
    }
    local_push_locked(current, cpu);
    atomic_fetch_add_u64(&preempt_count, 1);
    schedule_locked(flags);
}
