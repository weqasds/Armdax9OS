# ArmDax9OS

ArmDax9OS 是一个面向树莓派 3B（BCM2837 / Cortex-A53，AArch64）的**微内核**教学项目，目前以 QEMU `raspi3b` 为验证平台。内核只保留地址空间、线程调度、同步 IPC、能力和少量引导/时间基础设施；文件系统、设备服务和系统策略计划放到用户态服务中。

## 当前里程碑

仓库原先的嵌套骨架只有零散头文件和未完成实现，无法构建。当前分支已将源码提升到仓库根目录，并完成四个连续里程碑：

### M1 — 内核启动底座

- 低地址 `0x80000` 引导、EL1 切换、低地址恒等映射与高半区 `0xffff800000000000` 直映射。
- 高半区内核执行：用户态接管 `TTBR0` 后内核只通过 `TTBR1` 访问代码、数据和 MMIO。
- 伙伴系统、slab、PL011 引导控制台、异常向量与转储、通用定时器 IRQ、四核 SMP 上线。

### M2 — 微内核核心第一版

- **独立用户地址空间**：`kernel/aspace.c` 为每个任务建立独立的 4 KiB 页表，将嵌入式用户镜像映射为 EL0 只读可执行页，用户栈映射为 EL0 读写不可执行页。
- **内核对象与能力表**：`include/kernel/object.h` 定义对象类型和本地能力槽；系统调用只能通过能力槽索引和权限位访问 endpoint，不能直接传入内核对象地址。
- **线程与上下文切换**：`kernel/thread.c` 和 `arch/arm64/sched/context.S` 实现每线程 8 KiB 内核栈、初始 `pt_regs` 用户帧、阻塞与唤醒；M2 阶段先由 CPU0 运行用户线程。
- **同步 IPC**：`kernel/ipc.c` 实现 endpoint 的发送/接收等待队列和固定 4 字消息的同步会合传输；发送方与接收方互相阻塞/唤醒，内核用页表遍历安全复制用户缓冲区。
- **最小系统调用**：`SYS_DEBUG_PUTC`、`SYS_YIELD`、`SYS_IPC_SEND`、`SYS_IPC_RECV`、`SYS_THREAD_EXIT`、`SYS_GET_TICKS`。
- **EL0 用户程序**：`user/` 编译为固定地址 `0x20000000` 的用户镜像，嵌入内核后创建两个用户任务，通过同一 endpoint 能力槽完成 4 轮 ping/pong；并验证空能力槽会被拒绝。

### M3 — 多核抢占调度与能力撤销

- **四核 EL0 调度**：每 CPU 拥有独立 idle 上下文和定时器中断，四个 CPU 共享受 `scheduler_lock` 保护的全局 runqueue；调度器在上下文切换期间持有该锁，由恢复/新线程在进入用户态前释放，避免唤醒与切换的竞态。
- **时间片抢占**：每个 CPU 的通用定时器按 100 Hz 触发，中断返回 EL0 前检查 `need_resched`，将当前线程放回队列尾部并切换到下一线程；用户态死循环无法独占 CPU。
- **能力撤销与系统调用扩展**：新增 `SYS_CAP_REVOKE`（清除本线程能力槽，撤销后 IPC 返回 `KERR_PERM`）、`SYS_GET_CPU`、`SYS_DEBUG_WRITE`。用户日志通过内核安全复制 + 串口锁整行输出，多核并发时不会打散字符。
- **抢占压力测试**：创建 5 个 EL0 线程（一个纯用户态忙等 spinner + 两组独立的 ping/pong 客户端），4 个 CPU 先分到 spinner 和其中一组半任务，第五个线程留在队列中。只有定时器抢占能让排队线程获得 CPU，从而使两组 IPC 都在 spinner 持续运行的情况下完成；日志同时记录任务在 CPU 间迁移以及累计抢占次数。

### M4 — 资源回收与能力引用计数

- **zombie 线程回收**：线程退出后进入 `zombie_list`；在 `scheduler_lock` 保护下切换到下一线程或 idle 后，空闲 CPU 会回收已不在任何 CPU 上运行的 zombie。回收内容包括清空能力槽、递归释放用户地址空间的全部页表页和用户页、释放 8 KiB 内核栈和 TCB，`reaped` 计数在心跳中可见。
- **对象引用计数**：`kobject_get()/kobject_put()` 与能力槽绑定：授权/复制能力增加引用，撤销能力、线程销毁时减少引用；endpoint 的最后一个引用释放后真正 `kfree`，累计销毁数在心跳 `kobjects` 中可见。
- **能力复制系统调用**：新增 `SYS_CAP_COPY(dst, src, rights)`，只允许在当前线程能力空间内复制源能力权限的子集。pinger 把 endpoint 能力从槽 1 复制到槽 2，使用槽 2 完成全部 IPC；随后分别撤销槽 1 和槽 2，两次 IPC 调用都必须返回 `KERR_PERM`。
- **回收验证**：心跳日志同时给出 `preempts`、`reaped`、`kobjects`，最终出现 `reaped=4`（4 个已退出的 IPC 线程）和 `kobjects=2`（两个 endpoint 的最后一个能力引用释放后被销毁）。

更完整的设计说明见 [docs/microkernel.md](docs/microkernel.md)。

## 目录结构

```text
arch/arm64/       低地址引导、高半区入口、异常向量、页表、上下文切换、自旋锁、定时器
drivers/uart/     PL011 引导控制台（内核早期诊断设施）
kernel/           主入口、日志、panic、伙伴/slab、aspace、thread、ipc、syscall、微内核引导
include/          公共内核头文件、架构头文件、微内核对象/能力/线程接口
include/platform/ 树莓派 3 内存与外设地址定义
user/             EL0 用户镜像、用户链接脚本与嵌入式镜像生成模板
cmake/            裸机 AArch64 CMake 工具链
scripts/          构建、QEMU 启动与启动冒烟测试
.devcontainer/    可复现的 Ubuntu 24.04 构建容器
```

## 启动链路

1. 低地址 `_start` 在 EL1 选择独立的低地址引导栈，CPU0 建立低地址恒等表、内核高半区表和本地 IRQ 外设映射。
2. CPU0 打开 MMU 后跳转到高半区 `kernel_entry_high`，清零高半区 BSS 并进入 C 内核；低地址引导代码与引导页表留在 `.boot.*` 段。
3. 高半区内核初始化 PL011、伙伴系统、slab、通用定时器和从核。原始 `kernel8.img` 通过固件 spin table 进入低地址引导路径，ELF 路径则由 QEMU 直接启动四核。
4. `scheduler_init()` 为四个 CPU 建立 idle 上下文；从核上线后初始化各自的本地定时器，并在 `scheduler_ready` 上等待。CPU0 完成启动自检后，`kernel/microkernel.c` 建立两个 endpoint、五个用户地址空间和五个 EL0 线程，写入本地能力槽。
5. `scheduler_start()` 发布就绪标志，四个 CPU 同时从全局 runqueue 取任务并进入 EL0；每个 CPU 的定时器 tick 触发时间片轮转。IPC 对阻塞/唤醒后继续运行，任务退出后进入 zombie 列表，由空闲 CPU 在调度器锁内回收其页表、物理页、内核栈、TCB 和能力引用；忙等 spinner 则继续被时间片抢占，其余 CPU 打印心跳。

## 构建与运行

先在 WSL 的 Ubuntu 发行版中启动 Docker 守护进程；如果尚未安装，可执行 `sudo apt-get install docker.io`。然后构建本仓库的独立开发镜像：

```bash
cd /mnt/e/Code/Armdax9OS
docker build -f .devcontainer/Dockerfile -t armdax9os-kernel-dev:latest .
```

在容器中干净编译并运行启动测试：

```bash
docker run --rm -v "$PWD:/workspace" -w /workspace armdax9os-kernel-dev:latest \
    bash -lc 'rm -rf build && ./scripts/build.sh && ./scripts/test-boot.sh'
```

调试时可进入容器后单独运行：

```bash
./scripts/run-qemu.sh
```

产物位于 `build/kernel8.elf`、`build/kernel8.img`、`build/user_init.elf`、`build/user_init.bin` 与 `build/kernel8.map`。`kernel8.elf` 与 `kernel8.img` 均通过 QEMU `-kernel` 四核启动验证；`kernel8.img` 通过固件 spin table 唤醒从核，四个 CPU 都参与 EL0 调度和定时器抢占。

## 验证标志

启动成功后串口日志应包含：

```text
smp: 4/4 CPUs online, mask=0xf
[TEST] timer: PASS (...)
KERNEL_SELF_TEST: PASS
microkernel: 2 endpoints, 5 user threads, entering EL0 scheduler
[user] spinner online cpu=...
[user] pair A pinger online cpu=...
[user] pair B pinger online cpu=...
USER_IPC_TEST: PASS pair=A cpu=...
USER_IPC_TEST: PASS pair=B cpu=...
microkernel: reaped ... zombie threads (total=4)
microkernel: CPU... entering idle loop
KERNEL_ALIVE ticks=... cpu=... preempts=... reaped=4 kobjects=2 online=0xf
```

当前在 Ubuntu 24.04 开发容器（GCC 13.3、QEMU 8.2.2）中从干净目录编译；`scripts/test-boot.sh` 输出 `BOOT_TEST: PASS`。启动自检覆盖：伙伴系统多阶分配与合并、10 种大小的 `kmalloc/kfree` 读写校验、每 CPU 定时器 IRQ、四核上线、两组 EL0 同步 IPC、能力复制与撤销后的访问拒绝，以及心跳中的非零 `preempts`、`reaped=4`、`kobjects=2`。

## 下一步方向

- 增加线程创建/等待/销毁等系统调用，让首用户态服务能够派生 worker，并支持向其他线程槽位授权能力；
- 补充每 CPU runqueue、核间 IPI 唤醒，降低全局调度锁和定时器轮询带来的延迟；
- 将 UART、块设备等从内核引导控制台迁出为用户态服务进程，通过 IPC 提供；
- 完善用户态 fault 处理、等待队列超时与 IPC 取消，随后再引入 ELF 加载器和文件系统服务。
