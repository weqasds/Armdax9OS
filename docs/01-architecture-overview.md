# 01. 总体架构

## 1. 项目定位

ArmDax9OS 是一个教学型微内核。它的核心设计目标不是把所有功能放进 EL1，而是明确划分：

- **内核保留最小机制**：地址空间与页表、线程调度、同步 IPC、能力/对象、ELF 加载、异常与中断、物理页和内核对象分配。
- **用户态承担服务与策略**：控制台输出、块设备、文件系统、客户端测试和忙计算都在 EL0 运行，通过 capability + IPC 协作。
- **按能力授权而不是按全局名字访问**：用户调用只接收本地能力槽索引；endpoint 创建、权限子集复制/授予、撤销与引用计数都由内核校验。

当前验证平台为 QEMU `raspi3b`（BCM2837 模型，4 个 Cortex-A53 vCPU，1 GiB 内存）。尚未在真实树莓派 3B 板上实测。

## 2. 内核与用户态边界

```text
                       +-------------------------------------------+
                       |               EL0 用户态                  |
                       |  init                                      |
                       |   ├─ console 服务  ── SYS_CONSOLE_WRITE ──┐ |
                       |   ├─ block 服务                            | |
                       |   ├─ fs 服务 ── block RPC                 | |
                       |   ├─ fs-client ── fs RPC                  | |
                       |   └─ busy worker ×3                       | |
                       +------------------┬----------------------┘ |
                                          │ SVC / EL0 IRQ            │ 受能力保护的 console 后端
                       +------------------▼----------------------┐  │
                       |              EL1 微内核                  │◄─┘
                       |  异常/系统调用入口                       │
                       |  ELF64 加载 + 地址空间+能力/IPC/线程     │
                       |  每 CPU 队列 + 定时器抢占 + IPI + idle    │
                       |  伙伴系统 + slab + 串口锁 + 内核日志     │
                       +------------------┬----------------------+
                                          │
                       +------------------▼----------------------+
                       |           硬件 / QEMU 模型                |
                       |  4×ARMv8 CPU, Generic Timer, PL011,      |
                       |  BCM2836 local timer/mailbox, 1 GiB RAM  |
                       +-------------------------------------------+
```

内核仍包含 PL011 轮询输出代码，但它被拆成两种用途：

1. 内核自己的启动日志、panic、自检使用 `kprintf()`，由 `console_lock` 串行化。
2. 用户普通输出不能直接写设备，只能通过 `SYS_CONSOLE_WRITE` 并持有 `KOBJ_CONSOLE` 能力；该能力只授予 EL0 console 服务。该后端后续可继续下沉为 MMIO 设备能力。

## 3. 源码布局

```text
CMakeLists.txt                 内核与用户 ELF 构建
arch/arm64/
  boot/start.S                 低地址 _start、EL 降级、引导页表开关
  boot/entry.S                 高半区入口、每 CPU 高地址栈、secondary 等待
  boot/boot_mmu.c              低地址引导页表构建与 MMU 打开
  boot/vectors.S               异常向量、pt_regs 保存恢复、ret_to_user(_unlock)
  linker.ld                    低地址 .boot.* 与高半区内核的 VMA/LMA
  mm/mmu.c                     运行时页表寄存器打印
  mm/memcpy.S, memset.S, memmove.S
  sched/context.S              cpu_switch_to(prev, next)
  sync/spinlock.c              WFE/SEV 自旋锁
  irq/traps.c                  异常分发、本地 IRQ 源、panic 转储
  timer.c                      每 CPU 通用定时器、全局 tick、need_resched
drivers/uart/pl011.c           PL011 驱动
kernel/
  main.c                       启动主流程、secondary 上线、scheduler 启动
  microkernel.c                加载 ELF init、委托 console 能力
  aspace.c                     ELF64 加载、用户页表、克隆/销毁、用户复制
  thread.c                     TCB、每 CPU 队列、抢占、IPI、线程/能力 API
  ipc.c                        endpoint、等待队列、kobject 引用计数
  syscall.c                    x8 系统调用分发与参数校验
  printf.c                     kprintf/vkprintf/console_write 与串口锁
  panic.c                      致命错误停机
  init_tests.c                 页/slab/定时器自检
  mm/buddy.c, slab.c, mm.c     物理页与内核对象分配
include/
  arch/arm64/...              系统寄存器、MMU、平台定义、内核接口
  kernel/...                  对象、能力、aspace、thread、ipc、syscall ABI
  common/...                  类型、链表、自旋锁、原子、日志、宏
user/
  entry.S, main.c              EL0 init 与所有服务/测试任务
  linker.ld                    固定基址 0x20000000 的多段用户 ELF
  user_image.S.in              将 user_init.elf 嵌入内核 rodata
scripts/
  build.sh, run-qemu.sh, test-boot.sh
.devcontainer/Dockerfile       Ubuntu 24.04 交叉编译/QEMU 容器
```

## 4. 启动到用户的完整路径

1. **低地址引导**：`arch/arm64/boot/start.S::_start` 从 QEMU 加载地址 `0x80000` 进入，屏蔽 DAIF，根据 `MPIDR_EL1` 选择 `cpu_stacks` 对应的 16 KiB 栈，从 EL3/EL2 降到 EL1h（`switch_to_el1`）。
2. **CPU0 建页表并打开 MMU**：低地址 `boot_mmu_build_tables()` 建好 TTBR0 恒等映射、TTBR1 高半区映射和 0x40000000 本地外设映射，`boot_mmu_enable_primary()` 写 MAIR/TCR/TTBR/SCTLR 并 invalidate TLB/ICache。
3. **进入高半区**：CPU0 跳到 `kernel_entry_high`，把 SP 切到高地址 `cpu_stacks`，安装异常向量 `exception_vectors`，清高半区 BSS 后调用 `boot_main()`。
4. **从核上线**：ELF 路径下 QEMU 直接启动四核进入 `_start`；raw 镜像路径下 CPU0 写 BCM2836 spin-table（物理地址 0xe0/0xe8/0xf0）并 `sev` 唤醒从核。从核复用 CPU0 的引导页表打开 MMU 后进入高半区，等待 `scheduler_ready`。
5. **内核基础设施**：`boot_main()` 依次初始化 PL011/console 锁、伙伴系统、slab、每 CPU 通用定时器、调度器（为每 CPU 建 idle 对象），再释放从核。`kernel_main()` 等待四核 online，执行内存与定时器自检，打印首条 `KERNEL_ALIVE`。
6. **加载 ELF init**：`microkernel_start()` 用 `aspace_create_from_elf()` 把嵌入内核 rodata 的 `user_init.elf` 按段映射进 `0x20000000` 起的用户空间，创建槽 15 的 console 设备能力并授予 tid=1，然后 `scheduler_start()` 发布就绪标志，四核 idle 循环开始从 per-CPU 队列取任务。
7. **EL0 服务生态**：init 在 EL0 创建 3 个 endpoint，派生并启动 console、block、fs、fs-client 和 3 个 busy worker；client 完成文件读写测试；init 有序发送 QUIT、等待全部子线程、打印最终 PASS、撤销自身能力并退出。
8. **回收与空闲**：所有子线程由 init `WAIT` 回收，init 退出后成为孤儿 zombie 由空闲 CPU 自动回收。内核心跳展示 `reaped=8`、`kobjects=4`（3 个 endpoint + 1 个 console 对象）。

## 5. 运行期地址空间

```text
TTBR0（每用户任务独立）
  0x0000000020000000 ...   ELF64 PT_LOAD 段（RX 与 RW 分离）
  0x0000000070000000       4 KiB 用户栈（可读写不可执行）

TTBR1（所有 CPU 共享内核页表）
  KBASE + 0x00000000 ...   物理内存高半区直映射；含镜像所在首个 2 MiB 可执行块
  KBASE + 0x3F000000 ...   PL011 / GPIO 等外设（Device-nGnRE）
  KBASE + 0x40000000 ...   BCM2836 ARM local timer/mailbox（Device-nGnRE）
```

内核代码链接在高半区 `KBASE + physical` 地址；例如内核物理镜像从约 `0x92000` 开始，加载器把 ELF 的 `PT_LOAD` 放到对应低物理地址并清零目标段。`arch/arm64/boot/boot_mmu.c` 不依赖任何高半区符号，C 基础设施在进入 `kernel_entry_high` 后才开始使用。

## 6. 已完成的里程碑

| 里程碑 | 结果 |
| --- | --- |
| M1 | 低地址引导、高半区执行、页表/MMU、伙伴/slab、PL011、定时器、四核上线与自检 |
| M2 | 用户地址空间、线程帧、能力槽、同步 IPC、初版 EL0 任务 |
| M3 | 四核时间片抢占、能力撤销、多核安全日志、抢占压力测试 |
| M4 | zombie 回收、页表/物理页释放、kobject 引用计数、能力复制 |
| M5 | ELF64 加载、地址空间克隆、端点创建、线程派生/启动/等待、父子能力委派 |
| M6 | 每 CPU 运行队列、工作窃取、Mailbox IPI 唤醒与计数 |
| M7 | EL0 console/block/fs 服务与客户端、最小权限能力矩阵、有序停机与完整回收 |

## 7. 设计原则与当前限制

**已落实的原则**

- 用户页权限分离：RX 代码/rodata、RW 数据/BSS、RW+NX 栈；W+X 段被 ELF 加载器拒绝。
- 能力槽索引代替对象指针；父线程只能向未启动子线程授予权限子集；运行线程独占自己的 CSpace。
- 任意用户指针先检查范围并通过当前页表翻译后复制，不直接信任 EL0 地址。
- 所有上下文切换、等待队列、能力表和对象引用变化都由同一把 `scheduler_lock` 串行化；切换期间持锁保证“线程被唤醒但尚未切走”的竞态被消除。

**当前限制**

- 调度器仍用一把全局锁保护所有运行队列；每 CPU 队列和 IPI 已能降低唤醒延迟，但细粒度锁/每 CPU 锁尚未实现。
- 线程能力对象 `KOBJ_THREAD` 只是预留枚举，跨线程能力授予目前限定为“父线程向未启动子线程”。
- 普通用户控制台服务已经 EL0 化，但 UART 轮询后端仍由内核 `SYS_CONSOLE_WRITE` 提供，尚未将 UART MMIO 页作为设备能力直接映射给用户驱动。
- IPC 尚无超时/取消；slab 缓存页不会回收到伙伴系统；块设备与文件系统是内存态演示，不持久化。
- 真实树莓派 3B 硬件尚未实测。

详见 [08-roadmap.md](08-roadmap.md)。
