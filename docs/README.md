# ArmDax9OS 内核文档

本目录是 ArmDax9OS 的阅读入口，面向希望理解内核启动、内存管理、中断调度、能力 IPC、ELF 加载和 EL0 用户态服务的读者。文档描述的是当前 `main` 分支所包含的 M7 实现，而不是设计草案。

## 推荐阅读顺序

| 顺序 | 文档 | 内容 |
| --- | --- | --- |
| 1 | [01-architecture-overview.md](01-architecture-overview.md) | 项目定位、微内核边界、源码结构、任务协作与已完成里程碑 |
| 2 | [02-boot-mmu-memory.md](02-boot-mmu-memory.md) | 链接布局、低地址引导、高半区页表、地址空间与伙伴/slab |
| 3 | [03-irq-timer-smp.md](03-irq-timer-smp.md) | 异常向量、PL011、本地定时器、每 CPU 队列、抢占与 Mailbox IPI |
| 4 | [04-threads-lifecycle-elf.md](04-threads-lifecycle-elf.md) | TCB/上下文切换、线程生命周期、ELF64 加载、地址空间克隆与回收 |
| 5 | [05-capabilities-ipc-syscalls.md](05-capabilities-ipc-syscalls.md) | 能力表、引用计数、同步 IPC、用户指针检查与系统调用 ABI |
| 6 | [06-user-services.md](06-user-services.md) | init、console、block、fs、fs-client 与 busy worker 的协议和权限矩阵 |
| 7 | [07-build-test-debug.md](07-build-test-debug.md) | WSL Docker 构建、QEMU 运行、测试断言、日志与排错 |
| 8 | [08-roadmap.md](08-roadmap.md) | 已完成里程碑、已知限制与下一阶段方向 |

更偏设计总结的精简版本在 [microkernel.md](microkernel.md)。早期 AI 讨论稿、旧链接脚本草稿和 GCC 编译配置笔记已归档到 [archive/](archive/)，仅作历史参考，不代表当前实现。

## 一分钟了解

- 目标架构：树莓派 3B / BCM2837 / Cortex-A53，AArch64；验证平台 QEMU `raspi3b`。
- 内核运行在高半区 `0xffff800000000000`；低地址 `0x80000` 只保留引导代码。
- 内核只负责地址空间、线程与抢占调度、同步 IPC、能力对象、ELF64 加载、异常/中断和基础内存分配。
- 普通用户日志、块设备和文件系统都是 EL0 服务；init 由内核作为唯一 ELF64 用户镜像加载，再由 init 创建 endpoint、派生并启动其他任务。
- 系统调用通过 `svc #0` 进入，`x8` 为调用号；能力槽索引代替内核对象地址，32 字（256 字节）内联消息用于同步 IPC。
- 四个 CPU 均有独立的 per-CPU runqueue、本地 100 Hz 定时器和 Mailbox IPI 唤醒路径。

## 快速验证

在 WSL Ubuntu 中构建容器并运行：

```bash
cd /mnt/e/Code/Armdax9OS
docker build -f .devcontainer/Dockerfile -t armdax9os-kernel-dev:latest .
docker run --rm -v "$PWD:/workspace" -w /workspace armdax9os-kernel-dev:latest \
    bash -lc 'rm -rf build && ./scripts/build.sh && ./scripts/test-boot.sh'
```

一次成功启动会包含：

```text
[INFO] smp: 4/4 CPUs online, mask=0xf
KERNEL_SELF_TEST: PASS
[INFO] microkernel: ELF64 init loaded at entry 0x20000000, tid=1
CONSOLE_SERVICE: READY
FS_RPC_TEST: PASS
USERSPACE_SERVICES_TEST: PASS
KERNEL_ALIVE ticks=... cpu=... preempts=... ipis=... reaped=8 kobjects=4 online=0xf
BOOT_TEST: PASS
```

如果只关心某个模块，可从对应文档直接开始；需要理解跨模块关系时，按表中顺序阅读最连贯。
