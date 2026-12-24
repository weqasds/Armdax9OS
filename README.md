# ArmDax9OS

ArmDax9OS 是一个面向树莓派 3B（BCM2837 / Cortex-A53，AArch64）的**微内核**教学项目，目前以 QEMU `raspi3b` 为验证平台。内核只保留地址空间、线程调度、同步 IPC、能力对象、ELF 加载和少量引导/中断基础设施；控制台、块设备与文件系统服务运行在 EL0 用户态，通过带能力检查的 IPC 协作。

## 已完成里程碑

### M1 — 内核启动底座

- 低地址 `0x80000` 引导、EL1 切换、低地址恒等映射与高半区 `0xffff800000000000` 直映射。
- 高半区内核执行：用户态接管 `TTBR0` 后内核只通过 `TTBR1` 访问代码、数据和 MMIO。
- 伙伴系统、slab、PL011 引导控制台、异常向量与转储、通用定时器 IRQ、四核 SMP 上线。

### M2 — 微内核核心第一版

- 独立用户地址空间，用户代码页 EL0 只读可执行、用户栈 EL0 读写不可执行。
- 每线程内核栈、初始 `pt_regs` 用户帧、同步 endpoint IPC、基础能力槽和最小系统调用。
- 一个 32 字（256 字节）固定内联消息 ABI，内核通过页表遍历复制用户缓冲区。

### M3 — 多核抢占调度与能力撤销

- 四核 EL0 调度、100 Hz 每 CPU 定时器 tick、在 EL0 IRQ 返回路径按时间片抢占。
- `SYS_CAP_REVOKE`、`SYS_GET_CPU`、串口锁整行输出和多核抢占压力测试。

### M4 — 资源回收与能力引用计数

- zombie 线程在 `scheduler_lock` 保护下由空闲 CPU 回收：清理能力槽、递归释放用户页表/物理页/根页、8 KiB 内核栈和 TCB。
- `kobject_get()/kobject_put()` 绑定能力槽；endpoint 最后一个引用释放后真正释放。
- `SYS_CAP_COPY(dst, src, rights)` 复制权限子集，撤销后的槽位访问返回 `KERR_PERM`。

### M5 — ELF64 加载与线程/能力管理

- `kernel/aspace.c` 实现 ELF64 `PT_LOAD` 加载器：校验 ELF 头与程序头，按页映射 RX/RW 段并清零 BSS，支持深拷贝用户地址空间。
- 内核不再创建用户业务 endpoint，只加载并启动 ELF64 `init`，并通过能力槽 15 向 init 委托唯一的控制台设备能力。
- 新增 `SYS_ENDPOINT_CREATE`、`SYS_CAP_GRANT`、`SYS_THREAD_SPAWN`、`SYS_THREAD_START`、`SYS_THREAD_WAIT` 和带退出码的 `SYS_THREAD_EXIT`。父线程只能向尚未启动的子线程能力空间授予权限子集；启动后该线程独立拥有自己的 CSpace。
- 父线程可以等待并回收子线程；父线程退出时孤儿子线程自动转为可自动回收状态。

### M6 — 每 CPU 运行队列与 IPI 唤醒

- 每个 CPU 拥有独立 `cpu_local.runqueue`、可运行计数和 idle 等待标志；`choose_cpu_locked()` 按负载选择迁移目标，调度器支持空闲 CPU 抢占/窃取其他 CPU 队列中的任务。
- `scheduler_yield`/抢占路径先保证本地队列有另一可运行线程（必要时窃取），再 requeue 当前线程，避免自我抢占。
- 使用 BCM2836 Core Mailbox 0 作为核间 IPI：新就绪任务被放入睡眠 CPU 的队列时发送 IPI，唤醒 WFI 并通过 `CORE{MBOX}_RDCLR` 确认；100 Hz 本地定时器仍作为兜底 tick。
- `ipi_count` 与 `preempt_count` 在心跳中暴露，用于验证真实 IPI 唤醒与时间片抢占。

### M7 — EL0 用户态服务生态

`user/` 现在是一个多段 ELF64 镜像，内核通过 ELF 加载器将其放入 init 的地址空间。init 在 EL0 创建 endpoint、派生/启动子任务并仅授予必要能力：

| 任务 | 地址空间 | 获得的能力 | 行为 |
| --- | --- | --- | --- |
| init | 独立 ELF 地址空间 | 控制台设备槽 15、自建 endpoint 槽 0..2 | 创建并启动所有服务/客户端、等待、有序停机、撤销能力 |
| console 服务 | 克隆的独立地址空间 | 控制台设备槽 1（只写）、console endpoint 槽 2（只收） | 接收其他任务的日志消息，经 `SYS_CONSOLE_WRITE` 输出并串行化 |
| block 服务 | 克隆的独立地址空间 | block endpoint 槽 1（收发）、console endpoint 槽 2（只发） | 用私有 BSS 中的 8 个 128 字节扇区实现 READ/WRITE RPC |
| fs 服务 | 克隆的独立地址空间 | fs endpoint 槽 1、console 槽 2、block endpoint 槽 3 | 维护 4 个 inode 元数据，通过 block RPC 完成扇区读写 |
| fs-client | 克隆的独立地址空间 | fs endpoint 槽 1、console 槽 2 | 创建文件、写入 128/64 字节模式、读回校验；直接写控制台应被拒绝 |
| busy worker ×3 | 各自克隆地址空间 | console endpoint 槽 2（只发） | 纯用户态忙计算，用于在 >4 个可运行任务时验证抢占和跨核迁移 |

所有用户任务通过 `SYS_IPC_SEND/RECV` 使用同一个 32 字消息格式完成通信。客户端没有控制台设备能力，直接调用 `SYS_CONSOLE_WRITE` 必须返回 `KERR_PERM`；控制台输出全部经过 console 服务的 endpoint。init 在所有任务完成后发送 QUIT 请求、等待各服务退出，再撤销自身全部能力并退出；内核心跳最终显示 `reaped=8`（7 个子线程 + init）与 `kobjects=4`（3 个 endpoint + 1 个 console 对象）。

完整的内核阅读文档见 [docs/README.md](docs/README.md)（含架构、启动/MMU、中断调度、线程生命周期、能力 IPC、用户态服务与构建调试），精简设计说明见 [docs/microkernel.md](docs/microkernel.md)。

## 目录结构

```text
arch/arm64/       低地址引导、高半区入口、异常向量、页表、上下文切换、定时器、自旋锁
drivers/uart/     PL011 引导控制台（内核早期诊断 + capability-gated console 后端）
kernel/           主入口、日志、panic、伙伴/slab、ELF/aspace、thread、ipc、syscall、微内核引导
include/          内核对象/能力/线程/系统调用/架构接口
user/             ELF64 init 与服务实现、用户链接脚本、嵌入式 ELF 生成模板
scripts/          构建、QEMU 启动与启动冒烟测试
.devcontainer/    可复现的 Ubuntu 24.04 构建容器
```

## 构建与运行

先在 WSL 的 Ubuntu 发行版中启动 Docker 守护进程；如果尚未安装，可执行 `sudo apt-get install docker.io`。构建独立开发镜像：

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

产物位于 `build/kernel8.elf`、`build/kernel8.img`、`build/user_init.elf` 与 `build/kernel8.map`。`kernel8.elf` 与 `kernel8.img` 均通过 QEMU `-kernel` 四核启动验证；`kernel8.img` 通过固件 spin table 唤醒从核。

## 验证标志

启动成功后串口日志应包含：

```text
smp: 4/4 CPUs online, mask=0xf
KERNEL_SELF_TEST: PASS
microkernel: ELF64 init loaded at entry 0x20000000, tid=1
CONSOLE_SERVICE: READY
[fs-client] file 1 readback verified (128 bytes)
[fs-client] file 2 readback verified (64 bytes)
FS_RPC_TEST: PASS
USERSPACE_SERVICES_TEST: PASS
[console] service stopped
KERNEL_ALIVE ticks=... cpu=... preempts=... ipis=... reaped=8 kobjects=4 online=0xf
```

`scripts/test-boot.sh` 会断言上述关键标志、`preempts` 非零、`ipis` 非零、`reaped=8` 和 `kobjects=4`，全部满足后输出 `BOOT_TEST: PASS`。

## 下一阶段方向

- 让 `SYS_CAP_GRANT` 支持经过验证的线程能力对象，替代当前仅限父子关系、仅限启动前的能力委派；
- 为 IPC 等待队列增加超时、取消和非阻塞探测，补充用户态 fault 注入与系统调用模糊测试；
- 将 console 后端的 UART MMIO 映射也转为设备资源能力，进一步缩小内核中保留的驱动代码；
- 支持多 ELF 初始 ramdisk/文件命名加载、持久化块设备，以及真实树莓派 3B 固件启动验证。
