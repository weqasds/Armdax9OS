# 03. 异常、中断、定时器与多核抢占

## 1. 异常向量与现场保存

`arch/arm64/boot/vectors.S` 提供 16 项 AArch64 异常向量表 `exception_vectors`（2 KiB 对齐），按标准分组：

| 偏移 | 来源 | 使用情况 |
| --- | --- | --- |
| 0x000..0x180 | Current EL with SP0 (EL1t) 的 sync/IRQ/FIQ/SError | 内核不使用 EL1t 栈，保留兜底 |
| 0x200..0x380 | Current EL with SPx (EL1h) | 内核 SVC/IRQ/异常路径 |
| 0x400..0x580 | Lower EL AArch64 (EL0) | 用户 SVC、用户态定时器/外部 IRQ |
| 0x600..0x780 | Lower EL AArch32 | 保留（SVC 分发也接受 EC=0x11） |

`DEFINE_VECTOR_HANDLER` 为每个入口保存 272 字节 `struct pt_regs`：

```text
偏移   内容
0      x0,x1 ... x28,x29（两两 stp，共 240 字节）
240    x30
248    异常发生前的 SP（EL1h 入口取 sp+272；EL0 入口取 sp_el0）
256    elr_el1
264    spsr_el1
```

保存完现场后调用 C 函数 `trap_handler(regs, vector_id)`；返回前恢复 `elr/spsr/sp_el0` 与通用寄存器，`add sp,sp,#272; eret`。

两个特殊符号：

- `ret_to_user`：从栈上的 `pt_regs` 恢复并 `eret`；供新建线程第一次进入 EL0/被调度的入口使用。
- `ret_to_user_unlock`：新线程首次被调度时，先清 `scheduler_lock`（`stlr wzr,[x0]` + `sev`），再跳到 `ret_to_user`。因为调度器在上下文切换期间持有全局锁，新线程必须释放它才能继续。

## 2. `trap_handler` 的行为

`arch/arm64/irq/traps.c::trap_handler`：

1. 读取 `ESR_EL1`、`FAR_EL1`。
2. 若向量为 IRQ（EL1t/EL1h/EL0/AArch32 EL0）：调用 `handle_irq(regs)`；如果向量是 64-bit 用户 `VEC_EL0_IRQ`，再调用 `scheduler_preempt_from_irq()`。
3. 若为 EL0 64-bit 同步异常且 `EC=0x15`（SVC），或 AArch32 EL0 sync 且 `EC=0x11`：调用 `do_syscall(regs)`，返回值写入 `regs->x[0]`，返回用户继续执行。
4. 其余同步异常/FIQ/SError/非法向量：关闭 IRQ，打印 `[FATAL]`、向量、ESR、EC、ISS、FAR、ELR、SPSR 和全部寄存器，随后 `panic()` 停机。

这意味着用户程序非法内存访问或非法指令不会被静默吞掉：内核会打印完整现场并停机，QEMU 日志即以 `FATAL/PANIC` 结束。

`syscall.c::do_syscall()` 负责后续分发（详见 05 文档）。

## 3. 引导控制台：PL011

`drivers/uart/pl011.c` 驱动 BCM2837 PL011（物理基址 `0x3f201000`，QEMU `serial0`）：

- `uart_init()`：关 UART、把 GPIO14/15 设为 ALT0、清 ICR、按 48 MHz 时钟计算 115200 波特分频（IBRD=26、FBRD=3）、8N1+FIFO、使能 UART TX/RX。
- `uart_putc/puts`：轮询 `FR.TXFF`（bit5）为空后写 `DR`，`\n` 前自动补 `\r`。
- 所有寄存器使用 `KBASE + RASPI3_PL011_BASE` 高半区直映射地址；TTBR0 切到用户页表后低地址外设别名不可用。

内核日志 `kprintf()/vkprintf()` 和同步 console 写 `console_write()` 都通过 `kernel/printf.c` 的 `console_lock`（`spin_lock_irqsave`）串行化，多核同时输出不会撕裂字符。kernel 启动日志、panic 和 `SYS_CONSOLE_WRITE` 都共用这把锁。

用户普通输出不直接调用串口：EL0 console 服务接收 IPC 日志后，凭 `CAP_RIGHT_CONSOLE` 调用 `SYS_CONSOLE_WRITE`；客户端直接调用会被拒绝。内核仍负责轮询硬件，这是当前实现保留的最小后端。

## 4. 中断源：BCM2836 ARM-local 外设

树莓派 3 的四核本地外设在物理 `0x40000000`，高半区地址 `KBASE+0x40000000`。`include/platform/raspi3.h` 定义：

| 寄存器/功能 | 物理地址计算 | 用途 |
| --- | --- | --- |
| `TIMER_IRQCNTL(cpu)` | `0x40000040 + 4*cpu` | 每核中断控制：bit1=`CNTPNSIRQ`，写使能 |
| `MBOX_CTRL(cpu)` | `0x40000050 + 4*cpu` | Core Mailbox 控制，bit0 使能 mailbox0 IPI |
| `IRQ_SOURCE(cpu)` | `0x40000060 + 4*cpu` | 读取本核 IRQ 源：bit1 定时器物理非安全，bit4 mailbox0 |
| `MBOX_SET(cpu,box)` | `0x40000080 + 0x10*cpu + 4*box` | 向目标核 mailbox 置位，产生 IPI |
| `MBOX_RDCLR(cpu,box)` | `0x400000c0 + 0x10*cpu + 4*box` | 读并清除 mailbox；写 1 清除对应位 |

注：BCM2836 的 timer-control 与 mailbox-control 是两块不同寄存器（0x40 与 0x50）。`timer_init_cpu()` 同时写 `TIMER_IRQCNTL |= 1<<1` 和 `MBOX_CTRL = 1`。

## 5. 每 CPU 定时器与 tick

`arch/arm64/timer.c` 使用 ARM Generic Timer 的物理非安全 timer：

- 每个 CPU 执行 `timer_init_cpu(cpu)`：关闭 `CNTP_CTL_EL0`、写 `CNTP_TVAL_EL0 = freq/100`、打开 `CNTP_CTL_EL0=1`（ENABLE，不屏蔽中断）、使能对应核的 `CNTPNSIRQ` 与 mailbox0。
- `timer_init()`（CPU0）读取 `CNTFRQ_EL0`；若为 0 则设 62.5 MHz，计算每 10 ms 的 reload 值，清零 `tick_count`，再初始化 CPU0 的本地定时器。从核在 `secondary_main()` 中各自调用 `timer_init_cpu(cpu)`。
- `timer_handle_irq()`：
  1. `atomic_fetch_add_u64(&tick_count,1)` 更新全局 tick；
  2. `write_cntp_tval(timer_interval)` 重新装载本核下一次到期；
  3. `scheduler_timer_tick(cpu)` 置 `cpu_locals[cpu].need_resched=true`。

`TIMER_TICK_HZ=100`，实测 QEMU `CNTFRQ=62500000`，reload=625000。四核各自每 10 ms 产生一次 IRQ，因此活跃核数量会让 `KERNEL_ALIVE ticks=` 心跳累加更快；心跳由各空闲 CPU 在自己的空闲循环中按本地 `next_heartbeat_tick` 周期打印。

## 6. 中断处理 `handle_irq`

`arch/arm64/irq/traps.c::handle_irq` 每次读取本核 `IRQ_SOURCE`：

1. 若 `source & (1<<1)`：调用 `timer_handle_irq()`，清 source 中 bit1；
2. 若 `source & (1<<4)`：向本核 `MBOX_RDCLR(cpu,0)` 写 1 清除 IPI，再清 source 中 bit4；
3. 仍有未知源位时 `unhandled_irq_count++`，不打印以免中断风暴。

自检通过 `timer_unhandled_irqs()` 统计未知中断，要求 10 个 tick 内为 0。

## 7. 调度器数据结构与锁

`kernel/thread.c` 中：

```c
struct cpu_local {
    struct thread *current;        // 当前运行的 TCB（idle 时指向 idle）
    struct thread *idle;           // 每 CPU 独立 idle TCB
    struct list_head runqueue;     // 每 CPU 可运行队列
    u64 next_heartbeat_tick;
    u32 nr_runnable;
    volatile bool need_resched;
    volatile bool idle_waiting;    // 正在 WFI 等待，用于决定是否发 IPI
    bool idle_logged;
    u32 cpu_id;
};
```

全局 `scheduler_lock` 保护所有 per-CPU 队列、线程状态、endpoint 等待队列、能力表和 `kobject` 引用计数。调度器在**选择 next 到 `cpu_switch_to()` 完成之间持有该锁**，由接收 CPU 的新线程/恢复线程释放：

- 新线程：`ret_to_user_unlock`；
- 被恢复的旧线程：从 `schedule_locked()` 中的 `cpu_switch_to()` 返回到 `spin_lock_release()`；
- idle 被恢复：`scheduler_idle_loop()` 中 `cpu_switch_to()` 返回到 `spin_lock_release()`。

这样当另一个 CPU 获取锁并检查队列时，被切走的线程上下文和栈已不再被原 CPU 使用，消除了“已入队但原 CPU 尚未保存上下文”的竞态。代价是切换路径串行化，每 CPU 细锁留作后续优化。

## 8. 每 CPU 队列、负载选择与窃取

核心辅助函数：

- `local_push_locked(thread,cpu)`：设 `state=RUNNABLE`，加入 `cpu_locals[cpu].runqueue`，`nr_runnable++`；
- `local_pop_locked(cpu)`：从本地队首取线程，`nr_runnable--`；
- `choose_cpu_locked()`：计算每个 CPU 的 `load = nr_runnable + (current 非空且非 idle ? 1 : 0)`，选择 load 最小的 CPU（并列取低编号）；首次分发时负载低的空闲 CPU 优先；
- `enqueue_new_thread_locked(thread)`：选择目标 CPU、入其队列；若目标 CPU 的 `idle_waiting=true`，发 IPI；
- `runqueue_pop_any_locked(cpu)`：先取本 CPU 队列，再从下一个 CPU 轮询窃取一项；
- `prepare_local_switch_locked(cpu)`：用于 yield/抢占前保证本地队列有**另一个**可运行线程；若本地为空，则从其他 CPU 队列窃取一个放到本地队首，这样 requeue 当前线程到队尾后下一项不会是自己。

新线程/唤醒线程（`thread_make_runnable_locked`、`thread_start_user`、`thread_create_user`）都走 `enqueue_new_thread_locked`，可被分配给当时最空闲的核。调度器从阻塞/退出返回时用 `runqueue_pop_any_locked()`，本地无任务时自动工作窃取。

## 9. Mailbox IPI 唤醒

`send_resched_ipi(cpu)`：

1. 取 `phys_to_virt(RASPI3_LOCAL_MBOX_SET(cpu,0))`；
2. 写 `1` 到该寄存器，置目标核 mailbox0 pending；执行 `dsb ishst`；
3. `ipi_count++`（`atomic_fetch_add_u64`）。

目标 CPU 正在 `scheduler_idle_loop()` 中执行 WFI 时收到 IRQ：

1. 异常进入 EL1h IRQ，保存现场，`trap_handler` 调用 `handle_irq()`；
2. 读 `IRQ_SOURCE` 看到 bit4，写 `MBOX_RDCLR(cpu,0)=1` 清除；
3. 返回 WFI 后面的下一条指令；idle 循环回到顶部重新抢 `scheduler_lock`、检查队列、取到新任务并切换。

因为 `idle_waiting` 只在持 `scheduler_lock`、确认队列（含窃取）为空后置 true，再释放锁去 WFI，所以入队者与休眠者之间不存在丢失唤醒窗口：要么入队发生在休眠前（idle 会看到队列），要么发生在 `idle_waiting=true` 后（发 IPI）。即使 IPI 丢失或未启用，每 10 ms 定时器中断也会让 idle 重新检查队列，作为兜底。

## 10. 时间片抢占与主动让出

### 10.1 用户态抢占

1. 每 CPU 定时器到 10 ms，设置本 CPU `need_resched=true`；
2. 若当前运行在 EL0，异常返回到用户前，`trap_handler` 调用 `scheduler_preempt_from_irq()`；
3. 该函数检查当前线程存在、不是 idle、`need_resched` 为真，然后抢 `scheduler_lock`、清 need_resched、重新核对 current/state；
4. `prepare_local_switch_locked(cpu)` 确认有别的可运行工作；若没有（全系统只有当前可运行线程），放弃抢占直接返回，避免空转；
5. 否则把当前线程放回本地队尾、`preempt_count++`，调用 `schedule_locked()` 切换到下一线程；当前线程将来被再次调度时从 `schedule_locked()` 返回，恢复原用户帧并 `eret`。

因为抢占点位于“用户态中断返回前”，内核态临界区、持锁路径和系统调用中途都不会被调度器抢占；内核态代码自己通过阻塞/退出显式让出。

### 10.2 主动 yield

`SYS_YIELD -> thread_yield()` 与抢占类似，但由线程主动调用：加锁、如果本地没有其他可运行则从其他队列窃取/失败则直接返回，否则把当前线程入本地队尾并 `schedule_locked()`。当前实现中 IPC 阻塞与 `SYS_THREAD_WAIT` 是更常见的让出点。

### 10.3 阻塞/退出

`ipc_send/ipc_recv/thread_wait_user` 在持锁时把当前线程设为 `THREAD_BLOCKED` 并挂入对应等待关系，然后调用 `schedule_locked()`；`thread_exit()` 把线程设为 ZOMBIE、必要时唤醒 join waiter/加入自动回收链表，再调用 `schedule_locked()`。此时当前线程不重新入队，调度器直接从本地或窃取队列选下一个，或切回本 CPU 的 idle 对象。

## 11. idle 循环、回收与心跳

`scheduler_idle_loop(cpu)` 是每个 CPU 的真正“空闲线程”上下文，首次从高半区引导栈进入；调度出去时保存到 `cpu_locals[cpu].idle->context`：

1. 持 `scheduler_lock`：先 `reap_zombies_locked()` 回收父为 NULL 的 zombie；清 `need_resched` 与 `idle_waiting`；尝试从本地/其他队列弹任务。
2. 有任务则设置 `current/TPIDR`、切地址空间、`cpu_switch_to(&idle->context,&next->context)`；当 idle 以后被恢复时，从 `cpu_switch_to()` 返回，释放调度锁、恢复 IRQ flags、打印本次回收日志、继续循环。
3. 无任务则设置 `idle_waiting=true`，释放锁、开 IRQ、首次进入时打印 `microkernel: CPUx entering idle loop`，按 2 秒（200 tick）间隔打印：

```text
KERNEL_ALIVE ticks=<全局tick> cpu=<核> preempts=<累计抢占> ipis=<累计IPI> reaped=<累计回收线程> kobjects=<累计销毁对象> online=0x<mask>
```

然后执行 `wfi`。

注意 `idle_waiting` 在置 true 前确认所有队列都空；若随后有新任务被放入该 CPU 队列，`wake_cpu_if_idle_locked` 立即发 IPI。空闲心跳由各 CPU 独立打印，所以日志可能同一秒出现多行不同 CPU 的 `KERNEL_ALIVE`。

## 12. 调试中断/抢占问题的建议

- 启动级死锁先看是否打印了 `CONSOLE_SERVICE: READY`、`[init]` 日志；若完全停在 `entering EL0 scheduler`，检查异常向量/SP_EL1/TTBR0。
- 若用户态卡死但定时器 tick 仍前进，查看 `preempts` 是否增长；`preempts=0` 且 >4 个可运行任务时检查 `scheduler_preempt_from_irq` 是否被调用（必须由 EL0 IRQ 返回路径进入）。
- IPI 无效果时检查 `MBOX_CTRL=1`（0x50 寄存器而非 0x40）、`IRQ_SOURCE` bit4、`MBOX_RDCLR` 是否清掉 pending；不要用 timer control 寄存器使能 mailbox。
- 出现 `FATAL` Data Abort 时看 FAR：若 FAR 为低地址外设（0x3fxxxxxx/0x400000xx）说明某驱动在 TTBR0 切走后仍访问低地址，必须改为 `phys_to_virt()`。
