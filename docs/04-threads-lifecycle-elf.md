# 04. 线程生命周期、上下文切换与 ELF 加载

## 1. TCB 与上下文

`include/kernel/thread.h` 中每个用户线程由 `struct thread` 表示：

```c
struct thread {
    u64 id;
    struct cpu_context context;       // 内核栈切换点：x19..x30 + sp
    struct aspace *aspace;            // TTBR0 根与 ELF entry
    u64 kstack_base, kstack_top;      // 8 KiB 连续内核栈
    enum thread_state state;
    struct list_head run_node;        // 所在 CPU runqueue
    struct list_head wait_node;       // endpoint 发送/接收等待队列节点
    struct list_head zombie_node;     // 自动回收链表
    struct list_head all_node;        // 全局 thread_list（用于查找/孤立处理）
    struct capability caps[16];       // 本地 CSpace
    struct ipc_message ipc_message;   // 256 B 内核消息缓冲
    struct thread *parent;            // 创建它的用户父线程（init 为 NULL）
    struct thread *join_waiter;       // 正在 WAIT 此线程的父线程
    u64 exit_code;
};
```

`struct cpu_context`（13 个 `u64` = 104 字节）是 `cpu_switch_to()` 唯一保存的寄存器组，偏移由 `arch/arm64/sched/context.S` 固定：

```text
0:x19 8:x20 16:x21 24:x22 32:x23 40:x24 48:x25 56:x26
64:x27 72:x28 80:x29 88:x30 96:sp
```

每个 CPU 另外有 `cpu_locals[cpu].idle` 的 idle TCB，它不在 `thread_list`、不参与父子关系或等待；其运行栈是 `.stacks` 中的每 CPU 16 KiB 高半区引导栈，`context` 在首次从 idle 切出时保存。

## 2. 线程状态

```text
              THREAD_SUSPENDED
   spawn ────────┘  │
                   │ thread_start_user
                   ▼
   create ───── THREAD_RUNNABLE ──调度──► THREAD_RUNNING ──抢占/让出──┐
                      ▲                      │                       │
                      │ 等待队列唤醒          │ 阻塞/退出             │
                      └──── THREAD_BLOCKED   ▼                       │
                                            THREAD_ZOMBIE ──回收──► 释放
```

实际状态定义：`THREAD_UNUSED=0`、`THREAD_SUSPENDED`、`THREAD_RUNNABLE`、`THREAD_RUNNING`、`THREAD_BLOCKED`、`THREAD_ZOMBIE`。idle TCB 设为 `THREAD_RUNNING` 但不进入这些用户链表。

## 3. 初始帧与第一次进入 EL0

`thread_alloc(entry,arg,aspace)`：

1. `kzalloc(sizeof(struct thread))`（slab）得到 TCB；
2. `alloc_pages(1)` 分配连续 8 KiB 内核栈并清零；
3. 在 `kstack_top - sizeof(struct pt_regs)` 写初始用户帧：`elr=entry`、`sp=USER_STACK_TOP-16`、`x[0]=arg`、`spsr=0`（EL0t，DAIF 初始开放）；
4. 初始化 `context.x30=ret_to_user_unlock`、`context.sp=(u64)frame`，其余上下文为 0。

第一次调度到它时：

```text
cpu_switch_to(&prev_ctx, &child->context)
  ├─ 恢复 child 的 x19..x30=ret_to_user_unlock, sp=frame
  └─ ret -> ret_to_user_unlock
        ├─ stlr wzr,[scheduler_lock]; sev      // 释放调度锁
        └─ b ret_to_user
              ├─ 从 frame 恢复 elr/spsr/sp_el0 和 x0..x30
              └─ eret -> EL0 at entry，x0=arg
```

此后任何 SVC/IRQ 都在该线程的 8 KiB 内核栈上压入新的 `pt_regs`，并走标准 `trap_handler`。

## 4. 上下文切换与锁交接

`cpu_switch_to(prev, next)` 只保存/恢复 callee-saved 寄存器组、SP，并从 `next->x30` 执行 `ret`。由于调度器需要原子地完成“状态入队/出队 + 选择 next + 切换栈”，当前实现围绕以下规则工作：

- 调用 `schedule_locked(flags)` 前，`scheduler_lock` 必须已持有、当前 CPU IRQ 已关闭；
- `schedule_locked` 选择 `next`（本地/窃取；无任务则切到 `local->idle`），更新 `cpu_locals[cpu].current` 与 `TPIDR_EL1`、调用 `aspace_switch(next->aspace)`，再 `cpu_switch_to()`；
- 如果 `next` 是新线程，它在 `ret_to_user_unlock` 释放调度锁；
- 如果 `next` 是恢复线程，它返回到自己以前阻塞的 `schedule_locked()` 中，在那里 `spin_lock_release(&scheduler_lock); arch_irq_restore(flags); return;`；
- 如果 `next` 是 idle，它返回到 `scheduler_idle_loop()` 的 `cpu_switch_to()` 之后，释放锁、恢复自己的 flags，再继续检查队列；
- 当前线程下次从 `schedule_locked` 返回时已经运行在（可能不同的）CPU 上，`flags` 来自它自己的内核栈局部变量，因此 IRQ 状态能正确恢复（随后 `eret` 按 SPSR 返回用户态）。

新线程初始 `x30=ret_to_user_unlock` 的含义就是：它不能返回到某个不存在的 `schedule_locked` 调用点，必须显式释放上一个 CPU 为它持有的锁。

## 5. 创建、挂起、启动与父子关系

### 5.1 内核启动 init

`microkernel_start()`：

```c
aspace_create_from_elf(&init_aspace, user_image_start, image_size);
init_thread = thread_create_user(init_aspace->entry, 0, init_aspace);
console = kzalloc(...); kobject_init(console, KOBJ_CONSOLE);
thread_grant_cap(init_thread, 15, &console->object, CAP_RIGHT_CONSOLE);
// 释放 creator 临时引用，使 console 只由 init 的能力槽持有
```

`thread_create_user` 返回 parent=NULL、state=RUNNABLE 的用户线程，加入 `thread_list` 并按负载分配到某 CPU 队列。此时还可能没有 CPU 进入 idle，因此它只是排队，直到 `scheduler_start()` 发布 `scheduler_ready` 后由 CPU0 开始调度。

### 5.2 `SYS_THREAD_SPAWN(entry,arg)`

父线程调用时：

1. 校验当前不是 idle；
2. `aspace_clone_user(parent->aspace,&child_as)` 深拷贝地址空间（栈页清零）；
3. 检查 `aspace_translate(child_as,entry)!=0`，保证入口落在映射页；
4. `thread_alloc(entry,arg,child_as)`，取得 `child->id=next_thread_id++`；
5. 设置 `child->parent=parent`、`state=THREAD_SUSPENDED`，加入 `thread_list`，**不入队**；
6. 返回子线程 tid。

子线程在 `THREAD_SUSPENDED` 期间允许父线程通过 `SYS_CAP_GRANT` 填充其 CSpace；它不占 CPU、不能执行系统调用。

### 5.3 `SYS_THREAD_START(tid)`

仅父线程可调用；查找 `id==tid && parent==caller` 的子线程，要求 `state==THREAD_SUSPENDED`，然后 `enqueue_new_thread_locked(child)` 按负载放入某 CPU 队列，并在目标 CPU idle 时发 IPI。重复启动或传入非子线程 tid 返回 `KERR_INVAL`。

### 5.4 `SYS_THREAD_WAIT(tid, status_ptr)` 与 `SYS_THREAD_EXIT(status)`

- 子线程 `thread_exit(status)`：保存 `exit_code=status`、`state=ZOMBIE`。若有 `join_waiter`（正在等待它的父线程），清 waiter 并 `thread_make_runnable_locked(waiter)`；否则正常退出路径。若是父=NULL 的 init 或孤儿，则加入 `zombie_list` 等待 idle 自动回收。
- 父线程 `thread_wait_user` 循环：
  1. 加锁找 `find_child_locked(parent,tid)`；不存在或仍 SUSPENDED 返回 `KERR_INVAL`；
  2. 若已 ZOMBIE：取 `exit_code`，立刻 `thread_destroy_locked(child)`，解锁返回 0；系统调用层再把退出码 `copy_to_user` 到 `status_ptr`（可为 0 表示不关心）；
  3. 否则设置 `child->join_waiter=parent`、`parent->state=BLOCKED`、`schedule_locked(flags)`；被唤醒后重新找子线程。

### 5.5 孤儿与回收

`thread_destroy_locked(thread)` 在释放前：

1. 从 `thread_list`/`zombie_list` 摘除；
2. 遍历 `thread_list` 中仍以该线程为 `parent` 的子线程：把 `child->parent=NULL`；若子线程已 ZOMBIE，加入 `zombie_list`；若它曾以该线程为 `join_waiter` 则清掉；
3. 逐槽 `kobject_put()` 释放能力引用；
4. `aspace_destroy()` 递归释放页表/用户页/`struct aspace`；
5. `free_pages(kstack_base,1)` 释放 8 KiB 内核栈；
6. `kfree(thread)`；`reaped_total++`（atomic）。

自动回收由 `reap_zombies_locked()` 在 idle 循环持 `scheduler_lock` 时执行：逐个从 `zombie_list` 取头，断言没有任何 `cpu_locals[*].current` 指向该 TCB（保证其栈、页表不再被任何 CPU 使用），再销毁。父线程通过 WAIT 销毁的子线程也走 `thread_destroy_locked`，所以 `reaped_total` 统计所有被销毁的用户线程，包括两类回收路径。

在 M7 测试中：console、block、fs、fs-client、3 个 busy worker 共 7 个子线程由 init WAIT 回收；init 退出后无父线程，由 idle 自动回收，最终 `reaped=8`。

## 6. ELF64 用户镜像与链接布局

`user/linker.ld`：

```ld
ENTRY(_start)
. = 0x20000000;
.text : { KEEP(*(.text.entry)) *(.text .text.*) } :text     /* PT_LOAD RX */
.rodata : ALIGN(4096) { *(.rodata .rodata.*) } :text
. = ALIGN(4096);
.data : { *(.data .data.*) } :data                          /* PT_LOAD RW */
.bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) } :data
```

入口 `_start` 在 `.text.entry`，`user/entry.S` 调用 `user_main(x0=role)`；当前内核以 `role=0` 启动 init。子线程以函数地址 `console_service_main/fs_service_main/fs_client_main/busy_worker_main` 等作为入口，参数放在初始帧 `x[0]`，函数自身必须通过 `SYS_THREAD_EXIT` 退出或永久循环，不应返回 `_start`。

`CMakeLists.txt` 先生成 `user_init.elf`，再由 `user/user_image.S.in` 通过 `.incbin "@USER_IMAGE_ELF@"` 把它嵌入内核只读段 `user_image_start..user_image_end`。内核不再使用旧的 raw `.bin` 用户加载路径；`kernel/aspace.c` 只保留 ELF 加载器和克隆函数。

## 7. 地址空间加载器/克隆器/销毁器速览

| 函数 | 作用 | 关键约束 |
| --- | --- | --- |
| `aspace_create_from_elf(out,image,size)` | 校验 ELF、映射 `PT_LOAD` 页、映射用户栈、保存入口 | 拒绝 W+X、文件/内存越界、页对齐不一致、段页重叠、入口未映射 |
| `aspace_clone_user(source,&out)` | 深拷贝全部页表与用户页，保留 PTE 权限；清零新栈 | 子线程 `.data/.bss/.stack` 与父隔离；失败路径部分表可能泄漏（当前测试规模可接受） |
| `aspace_destroy(as)` | 递归释放 L0-L3 表与叶页、释放 `struct aspace` | 调用者保证该 aspace 不 current 于任何 CPU；仅支持 4K 叶页 |
| `copy_from_user(...)` | 从用户图像/栈按页复制到内核 | 范围 `[0x20000000,0x70001000)`，经页表翻译 |
| `copy_to_user(...)` | 写回用户栈 | 仅 `[0x70000000,0x70001000)`，防止改写 RX 页 |

## 8. 线程调试检查表

- `PASS` 后无输出/心跳 `reaped` 不增加：检查父线程是否调用 `SYS_THREAD_WAIT`、子线程是否到达 `SYS_THREAD_EXIT`；grep `PANIC/FATAL`。
- `SYS_THREAD_SPAWN` 返回 `-1`：入口参数应指向当前地址空间已映射页；新函数在用户 ELF 中编译时不要被 `--gc-sections` 丢弃（它通过 `init_main` 取地址引用，会被保留）。
- 子线程读父全局变量看到旧值：`aspace_clone_user` 在 spawn 时深拷贝，之后的修改不会共享；这是当前独立地址空间模型的预期行为。
- 父线程已经退出但子线程仍运行：父回收时会把孤儿 `parent` 置 NULL，子线程退出后由 idle 自动回收。
- 内核日志出现 `BUG ... thread_current() == thread`：不要在 `thread_destroy_locked` 中销毁当前 CPU 正在执行的 TCB；自动回收只发生在 idle 上下文，WAIT 只销毁其他 zombie。
