# ArmDax9OS 微内核设计说明

## 1. 边界与原则

ArmDax9OS 的目标形态是微内核，不是把文件系统、设备驱动和进程管理塞进 EL1 的宏内核。当前 M3 里程碑已经落实以下边界：

| 组件 | 所在位置 | 当前职责 |
| --- | --- | --- |
| 地址空间与页表 | `kernel/aspace.c` | 用户页表创建、用户页映射、虚拟地址翻译、跨地址空间复制 |
| 线程与调度 | `kernel/thread.c`、`arch/arm64/sched/context.S` | TCB、内核栈、初始用户帧、运行队列、上下文切换 |
| 同步 IPC | `kernel/ipc.c` | endpoint 等待队列、发送/接收阻塞与唤醒、消息会合 |
| 能力与对象 | `include/kernel/object.h`、`kernel/syscall.c` | 对象类型、每线程本地能力槽、权限检查 |
| 系统调用入口 | `arch/arm64/irq/traps.c`、`kernel/syscall.c` | EL0 `svc` 捕获与最小系统调用分发 |
| 内存分配底座 | `kernel/mm/*` | 伙伴系统页分配与按大小分级的 slab |
| 引导控制台/定时器 | `drivers/uart/pl011.c`、`arch/arm64/timer.c` | 加锁的早期诊断输出、每 CPU 100 Hz 抢占时基；后续将迁出策略与设备服务 |
| 用户态服务 | `user/` | 独立 EL0 镜像，只能通过系统调用和能力访问内核服务 |

内核不信任用户传入的指针：`copy_from_user`/`copy_to_user` 先做范围检查，再走当前地址空间页表得到物理页，经高半区直映射完成复制，不直接解引用用户地址。用户镜像页是 EL0 只读可执行、EL1 不可执行；用户栈是 EL0 读写、不可执行。

## 2. 地址空间布局

内核运行在高半区，`KBASE = 0xffff800000000000`：

```text
0xffff800000000000 + 物理地址   内核高半区 / 直接映射（TTBR1，EL1 only）
0x20000000                       用户镜像（每个任务独立页表、独立物理页）
0x70000000 .. 0x70001000         用户栈（每任务一页读写、不可执行）
```

启动阶段低地址 `0x80000` 的 `_start`、引导页表和引导栈位于 `.boot.text/.boot.data/.boot.bss`。CPU0 打开 MMU 后通过高地址 `kernel_entry_high` 进入 C 内核；在创建用户线程前不再使用低地址执行路径。调度器切换到某个用户线程时把该线程的页表根写入 `TTBR0_EL1` 并刷新 TLB；内核代码、堆和 MMIO 只通过 `TTBR1` 访问。

## 3. 对象与能力

`struct kobject` 是所有内核对象的最小头部，当前对象类型为 `KOBJ_ENDPOINT`。每个线程包含 16 个本地能力槽：

```c
struct capability {
    struct kobject *object;
    u32 rights;
};
```

用户系统调用只接收本地槽索引（例如 `x0 = 1`），不接收对象指针。`resolve_endpoint()` 检查槽索引、对象类型和 `CAP_RIGHT_SEND/RECV`，任一不满足即返回 `KERR_PERM`。启动代码为两组用户线程分别写入 endpoint A/B 的槽 1。M3 新增 `SYS_CAP_REVOKE`：pinger 完成 IPC 后撤销自己的槽 1，再调用 `SYS_IPC_SEND` 必须得到 `KERR_PERM`。

当前 `refcount` 仍只是对象头部字段，尚未实现对象/地址空间回收；能力撤销只清除当前线程的本地槽，不会释放仍被其他线程引用的 endpoint。

## 4. 线程、地址空间与调度

每个用户线程拥有：

- 一块 8 KiB 连续内核栈；
- 一个初始 `pt_regs` 帧（`x0..x30, sp, elr, spsr`），`spsr=0` 表示返回 EL0t 且开启中断；
- 一个独立 `aspace`（页表根物理地址）；
- 上下文 `struct cpu_context`，保存 `x19..x30` 和内核栈指针。

新建线程的上下文字段 `x30 = ret_to_user_unlock`、`sp = &初始帧`：第一次被 `cpu_switch_to()` 恢复后，先释放调度器锁，再由 `ret_to_user` 把初始帧恢复到 EL0。此后任何 SVC/IRQ 都在当前线程内核栈上构造 `pt_regs`。线程在 IPC 等待队列中阻塞时调用 `schedule_locked()`，把内核栈挂起；被唤醒后从原先的 `cpu_switch_to()` 返回并沿系统调用路径回到用户态。

M3 让四个 CPU 都参与用户线程调度：

- `kernel/thread.c` 为每个 CPU 分配独立的 idle 对象，每个 CPU 在自身高半区引导栈上进入 `scheduler_idle_loop()`。
- 全局 runqueue、线程状态、endpoint 等待队列和能力表修改都由 `scheduler_lock` 保护。调度器从选择 `next` 到完成 `cpu_switch_to()` 一直持锁，新线程在 `ret_to_user_unlock` 中释放，恢复的旧线程在 `schedule_locked()` 返回处释放；这消除了“线程已被唤醒但原 CPU 尚未保存其内核上下文”的竞态。
- 每个 CPU 的本地定时器以 100 Hz 触发。`timer_handle_irq()` 原子递增全局 tick 并设置本 CPU 的 `need_resched`；`trap_handler()` 在 EL0 IRQ 返回前调用 `scheduler_preempt_from_irq()`，将当前线程放回全局队列尾部并切换到下一可运行线程。
- 当前仍使用单个全局 runqueue 和跨上下文切换持有的全局锁，优先保证第一版多核正确性；每 CPU runqueue、细锁和 IPI 唤醒留在后续阶段。

## 5. 同步 IPC

endpoint 提供一个同步会合通道，等待队列的入队、出队、阻塞和唤醒均在 `scheduler_lock` 保护下完成：

```c
struct ipc_message { u64 words[4]; };
struct endpoint {
    struct kobject object;
    struct list_head send_waiters;
    struct list_head recv_waiters;
};
```

规则：

1. `SYS_IPC_SEND` 先把用户消息复制到发送线程的内核缓冲。若已有接收者等待，则把消息复制到接收者的内核缓冲、唤醒接收者并立即返回；否则发送者进入 endpoint 的发送等待队列并阻塞。
2. `SYS_IPC_RECV` 若发现发送者等待，则取出消息、唤醒发送者并复制到接收线程用户缓冲后返回；否则进入接收等待队列阻塞，待发送者投递消息并唤醒后再复制到用户缓冲。
3. 同步会合期间最多保留“发送者内核缓冲中的一条消息”和一个等待接收缓冲，避免跨地址空间直接访问对方用户页。

`user/main.c` 现在创建 5 个 EL0 任务：一个纯用户态忙等 spinner，以及两组独立的 pinger/ponger。创建顺序让 4 个 CPU 先拿到 spinner、pair A 的两个任务和 pair B 的 pinger，pair B 的 ponger 留在队列中；因此若没有时间片抢占，pair B 会永久缺一方而失败。实测中两组 IPC 都完成，任务发生 CPU 迁移，心跳行中的 `preempts` 大于 0。用户日志通过 `SYS_DEBUG_WRITE` 整行输出，内核用串口锁避免多核交错。

## 6. 下一阶段

1. **生命周期与回收**：zombie 线程的 TCB/内核栈、用户地址空间页表和物理页回收，`kobject` 引用计数与 endpoint 释放。
2. **线程/能力系统调用**：`cap_copy/cap_grant`、线程创建/等待/销毁，使用户态 init 服务能够派生 worker 并委派能力。
3. **调度器扩展**：每 CPU runqueue、核间 IPI 唤醒、公平时间片与等待队列超时/取消。
4. **用户态服务化**：把控制台、块设备和文件系统服务放到 EL0，通过 IPC 暴露服务端点；内核只保留引导诊断控制台与时间/调度基础设施。
5. **用户态加载**：从 ELF 加载多段镜像并按段权限映射，替代当前嵌入式单镜像引导方式。
