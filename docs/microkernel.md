# ArmDax9OS 微内核设计说明

## 1. 边界与原则

ArmDax9OS 采用微内核边界：内核只实现地址空间、线程/调度、同步 IPC、能力对象、ELF 加载、异常/中断和内存分配；控制台、块设备、文件系统与测试客户端均运行在 EL0 用户态。

| 组件 | 位置 | 当前职责 |
| --- | --- | --- |
| 地址空间与 ELF | `kernel/aspace.c` | ELF64 加载、用户页表、权限映射、用户内存复制、地址空间克隆与销毁 |
| 线程与调度 | `kernel/thread.c`、`arch/arm64/sched/context.S` | TCB、每 CPU 队列、时间片抢占、IPI 唤醒、父子关系与线程生命周期 |
| 同步 IPC | `kernel/ipc.c` | endpoint 等待队列、32 字同步消息、`kobject` 引用计数与释放 |
| 能力与对象 | `include/kernel/object.h`、`kernel/syscall.c` | 本地能力槽、endpoint/console 对象、权限检查与对象生命周期 |
| 系统调用入口 | `arch/arm64/irq/traps.c`、`kernel/syscall.c` | EL0 `svc` 捕获、异常转储与系统调用分发 |
| 内存底座 | `kernel/mm/*` | 伙伴系统页分配与按大小分级的 slab |
| 引导串口/定时器 | `drivers/uart/pl011.c`、`arch/arm64/timer.c` | 内核早期诊断、100 Hz 抢占时基；普通用户输出经 console 服务 |
| 用户态服务 | `user/main.c` | ELF64 init、console、block、fs 服务、fs-client 与 busy worker |

内核不信任用户传入的指针：`copy_from_user` 只能读取映射在 `[USER_IMAGE_BASE, USER_STACK_TOP)` 内的图像页或栈页；`copy_to_user` 只允许写入用户栈页，防止用户通过系统调用改写只读代码/数据页。复制时逐页通过当前地址空间页表翻译到物理页，经高半区直映射进行，不在内核中直接解引用未经校验的用户地址。

## 2. 地址空间与 ELF64 加载

内核运行于高半区 `KBASE = 0xffff800000000000`，`TTBR1` 提供内核镜像和 1 GiB 物理直映射；低地址 `.boot.*` 仅在引导阶段使用，打开 MMU 后跳转到高半区 `kernel_entry_high`。用户态使用独立 `TTBR0` 页表：

```text
TTBR0:  ELF PT_LOAD 段（RX 与 RW 分离） + 每任务 0x70000000 用户栈
TTBR1:  高半区内核代码/数据、物理直映射、MMIO 与本地中断控制器
```

`aspace_create_from_elf()` 校验 ELF64 little-endian AArch64 EXEC 文件头和程序头，遍历每个 `PT_LOAD`：

- 拒绝 W+X 段、文件越界、页对齐不一致或映射重叠；
- 为每个段页分配零页，从 ELF 文件复制 `p_filesz` 字节，BSS 余量保持为零；
- PF_W 映射为 EL0 读写不可执行，PF_X 映射为 EL0 只读可执行，其余只读不可执行；
- 单独映射清零的用户栈页，并确认 ELF 入口落在已映射用户页中。

`aspace_clone_user()` 深拷贝页表、用户页和权限位（栈页清零），为 `SYS_THREAD_SPAWN` 提供每个子任务独立地址空间。`aspace_destroy()` 递归释放 L0-L3 页表页、每个用户页、根页与 `struct aspace`。

## 3. 对象、能力与生命周期

`struct kobject` 是所有对象的最小头部，当前类型包括 `KOBJ_ENDPOINT` 与 `KOBJ_CONSOLE`。每线程有 16 个本地能力槽：

```c
struct capability {
    struct kobject *object;
    u32 rights;
};
```

- `CAP_RIGHT_SEND`/`CAP_RIGHT_RECV` 控制 endpoint IPC；`CAP_RIGHT_CONSOLE` 控制唯一内核 console 后端。
- `SYS_ENDPOINT_CREATE` 在当前线程空闲槽中创建 endpoint 能力。
- `SYS_CAP_GRANT(target_tid, src_slot, dst_slot, rights)` 只允许父线程向**尚未启动**（`THREAD_SUSPENDED`）的子线程授权权限子集；线程启动后独立拥有自己的 CSpace，父线程不能再并发修改其槽位。
- `SYS_CAP_COPY` 只在当前线程能力空间内复制权限子集；`SYS_CAP_REVOKE` 清除本地槽。
- `kobject_get()/kobject_put()` 与能力槽绑定：激活/复制槽增加引用，撤销、覆盖和线程销毁减少引用；endpoint 最后一个引用释放时确认等待队列为空并释放，console 对象同理。`kobjects` 心跳计数验证最终释放数量。

启动时内核仅创建一个 console 设备对象并以槽 15 授予 init；init 把它委托给 console 服务，其余 endpoint 全部由 EL0 init 通过系统调用创建和分发。内核不预创建任何用户业务 endpoint。

## 4. 线程、调度、IPI 与回收

每个用户线程具有：

- 8 KiB 连续内核栈与初始 `pt_regs` 帧（EL0t，DAIF 初始开放）；
- 独立 `aspace` 与 `struct cpu_context`（`x19..x30`、内核栈指针）；
- 父子关系 `parent`、等待者 `join_waiter`、退出码与全局线程链表节点。

### 4.1 线程 API

| 系统调用 | 语义 |
| --- | --- |
| `SYS_THREAD_SPAWN(entry, arg)` | 克隆当前地址空间，分配内核栈/TCB，子线程进入 `THREAD_SUSPENDED` 并返回 tid |
| `SYS_CAP_GRANT(...)` | 父线程向挂起的子线程槽位授予能力子集 |
| `SYS_THREAD_START(tid)` | 父线程把挂起子线程变为可运行并入队 |
| `SYS_THREAD_WAIT(tid, status_ptr)` | 阻塞等待子线程变为 zombie，取回退出码并回收其资源 |
| `SYS_THREAD_EXIT(status)` | 保存退出码；有父线程时唤醒 join waiter，父线程退出时孤儿子线程自动转为可自动回收 |

### 4.2 每 CPU 调度队列与 IPI

- `cpu_locals[cpu].runqueue` 是每 CPU 可运行队列，`nr_runnable` 与当前运行线程共同作为负载估计；`choose_cpu_locked()` 为新就绪线程选择负载最低的 CPU。
- 全局 `scheduler_lock` 保护线程状态、队列、等待队列和能力表。调度器在 `cpu_switch_to()` 期间持有该锁，新线程在 `ret_to_user_unlock` 中释放，恢复的旧线程在 `schedule_locked()` 返回处释放。
- 当前线程阻塞/退出时从本 CPU 队列取下一线程；本地为空时从其他 CPU 队列窃取，实现工作窃取。
- 时间片路径与主动让出路径先保证本地存在另一可运行线程（必要时从其他 CPU 窃取），再把当前线程排到本 CPU 队列尾部，避免自我抢占。
- 每个 CPU 的通用定时器 100 Hz 触发；`timer_handle_irq()` 原子递增 tick 并设置本 CPU 的 `need_resched`；EL0 IRQ 返回前调用 `scheduler_preempt_from_irq()` 完成抢占。
- BCM2836 Core Mailbox 0 用作 IPI：向睡眠 CPU 入队新线程时写其 `MBOX_SET` 并打开目标 CPU `MBOX_CTRL`；中断处理读取源寄存器后写 `MBOX_RDCLR` 清除。心跳中的 `ipis` 计数反映真实发送次数。

### 4.3 zombie 回收

`thread_exit()` 在持锁时进入 `THREAD_ZOMBIE` 并记录退出码。有父线程的退出唤醒 `join_waiter`，由父线程 `SYS_THREAD_WAIT` 回收；无父线程的 zombie 加入 `zombie_list`，由空闲 CPU 在 `scheduler_idle_loop()` 持锁执行 `reap_zombies_locked()`。回收前断言无 CPU 的 `current` 指向该 zombie，随后清除能力槽、释放地址空间、内核栈和 TCB。父线程销毁时会把其子线程的 `parent` 置空，已退出的孤儿子线程进入自动回收队列。`reaped` 计数最终应等于全部已退出用户线程数。

## 5. 同步 IPC

endpoint 提供一个同步会合通道，消息固定为 32 个 `u64`（256 字节）：

```c
struct ipc_message { u64 words[32]; };
struct endpoint {
    struct kobject object;
    struct list_head send_waiters;
    struct list_head recv_waiters;
};
```

发送者先把用户消息复制到自己的内核缓冲；若有接收者等待则复制到接收者内核缓冲并唤醒，否则挂入发送等待队列并阻塞。接收者若发现发送者等待则取走消息并唤醒发送者，否则进入接收队列阻塞，发送者投递后再复制到自己的用户缓冲。整个过程由 `scheduler_lock` 串行化，最多保留一条已投递消息在 TCB 内核缓冲中，不跨地址空间直接访问其他任务的用户页。

## 6. EL0 用户态服务

ELF64 init 在 EL0 按最小权限启动所有任务：

```text
init (slot15=console_device, 自建 endpoint 槽 0..2)
 ├── console 服务: slot1=console_device(WRITE), slot2=console_ep(RECV)
 ├── block 服务:   slot1=block_ep(SEND|RECV), slot2=console_ep(SEND)
 ├── fs 服务:      slot1=fs_ep(SEND|RECV), slot2=console_ep(SEND), slot3=block_ep(SEND|RECV)
 ├── fs-client:    slot1=fs_ep(SEND|RECV), slot2=console_ep(SEND)
 └── busy worker×3: slot2=console_ep(SEND)
```

- **console 服务**：轮询 console endpoint；`CONSOLE_LOG` 消息把负载经 `SYS_CONSOLE_WRITE(console_device_cap, ...)` 写给内核 console 后端，`CONSOLE_QUIT` 退出。后端只检查 `KOBJ_CONSOLE` 与 `CAP_RIGHT_CONSOLE`；客户端尝试用 endpoint 槽直接写控制台返回 `KERR_PERM`。
- **block 服务**：在私有 BSS 中维护 8 个 128 字节扇区；`BLK_READ`/`BLK_WRITE`/`BLK_QUIT` 通过 block endpoint 同步 RPC。
- **fs 服务**：维护 4 个 inode（used/sector/size）；`FS_CREATE` 分配扇区，`FS_WRITE`/`FS_READ` 通过 block endpoint 做扇区 RPC，`FS_QUIT` 退出。数据不留在 fs 服务缓存中，读回必须经过 block 服务。
- **fs-client**：先验证直接 `SYS_CONSOLE_WRITE` 被拒绝，再创建两个文件、写入 128/64 字节模式并读回逐字校验，输出 `FS_RPC_TEST: PASS`。
- **busy worker×3**：纯用户态乘法循环，制造超过 4 个可运行任务的场景，验证定时器抢占与 IPI 唤醒能让服务与客户端在忙等任务存在时继续推进。
- **有序停机**：init 等待 client 与三个 worker，发送 FS_QUIT/BLK_QUIT 并等待对应服务退出，最后经 console endpoint 打印 `USERSPACE_SERVICES_TEST: PASS`，发送 CONSOLE_QUIT 并等待 console 退出，再撤销自身全部能力并退出。内核最终回收 7 个子线程 + init 自身，共 `reaped=8`；释放 3 个 endpoint + 1 个 console 对象，共 `kobjects=4`。

## 7. 后续工作与已知限制

1. 深度支持每 CPU 细锁与线程能力对象，解除当前全局 `scheduler_lock` 和父子关系对能力委派的限制。
2. 为 IPC 等待队列增加超时/取消，补充用户态 fault 注入与系统调用模糊测试。
3. 把 UART MMIO 设备资源也转为可映射设备能力，进一步减少内核保留的驱动代码。
4. 支持多 ELF initramfs 命名加载、持久化块设备，并在真实树莓派 3B 硬件验证固件路径。
