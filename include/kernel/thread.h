#pragma once

#include <common/list.h>
#include <common/lock.h>
#include <common/types.h>
#include <kernel/aspace.h>
#include <kernel/ipc.h>
#include <kernel/irq.h>
#include <kernel/object.h>
#include <kernel/syscall.h>
#include <platform/raspi3.h>

/* Callee-saved context switched by arch/arm64/sched/context.S. */
struct cpu_context {
    u64 x19;
    u64 x20;
    u64 x21;
    u64 x22;
    u64 x23;
    u64 x24;
    u64 x25;
    u64 x26;
    u64 x27;
    u64 x28;
    u64 x29;
    u64 x30;
    u64 sp;
};

enum thread_state {
    THREAD_UNUSED = 0,
    THREAD_SUSPENDED,
    THREAD_RUNNABLE,
    THREAD_RUNNING,
    THREAD_BLOCKED,
    THREAD_ZOMBIE,
};

struct thread {
    u64 id;
    struct cpu_context context;
    struct aspace *aspace;
    u64 kstack_base;
    u64 kstack_top;
    enum thread_state state;
    struct list_head run_node;
    struct list_head wait_node;
    struct list_head zombie_node;
    struct list_head all_node;
    struct capability caps[CAP_MAX_SLOTS];
    struct ipc_message ipc_message;
    struct thread *parent;
    struct thread *join_waiter;
    u64 exit_code;
};

struct cpu_local {
    struct thread *current;
    struct thread *idle;
    struct list_head runqueue;
    u64 next_heartbeat_tick;
    u32 nr_runnable;
    volatile bool need_resched;
    volatile bool idle_waiting;
    bool idle_logged;
    u32 cpu_id;
};

extern struct cpu_local cpu_locals[PLAT_CPU_NUM];
extern struct spin_lock scheduler_lock;
extern char ret_to_user[];
extern char ret_to_user_unlock[];
extern void cpu_switch_to(struct cpu_context *prev, struct cpu_context *next);
extern volatile u32 online_mask;

void scheduler_init(void);
void scheduler_start(void);
void scheduler_cpu_start(u64 cpu);
void scheduler_timer_tick(u32 cpu);
void scheduler_preempt_from_irq(void);
struct thread *thread_create_user(u64 entry, u64 arg, struct aspace *aspace);
void thread_grant_cap(struct thread *thread, unsigned int slot,
                      struct kobject *object, u32 rights);
long thread_cap_revoke(struct thread *thread, u64 slot);
long thread_cap_copy(struct thread *thread, u64 dst_slot, u64 src_slot, u64 rights);
long thread_cap_grant(struct thread *caller, u64 target_tid, u64 src_slot,
                      u64 dst_slot, u64 rights);
long thread_endpoint_create(struct thread *thread);
long thread_spawn_user(u64 entry, u64 arg);
long thread_start_user(struct thread *parent, u64 tid);
long thread_wait_user(struct thread *parent, u64 tid, u64 *exit_code);
void thread_make_runnable_locked(struct thread *thread);
void thread_yield(void);
void thread_exit(u64 status);
void schedule_locked(u64 flags);

static inline struct thread *thread_current(void)
{
    u64 value;

    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(value));
    return (struct thread *)value;
}
