# ArmDax9OS

面向树莓派 3B（BCM2837 / Cortex-A53，AArch64）的宏内核教学项目，目前以 QEMU `raspi3b` 为验证平台。

## 当前里程碑

仓库原先只有零散的头文件、AI 生成的伪代码和空的 CMake 文件，无法构建。当前分支已把源码提升到仓库根目录，并按职责重新组织：

```text
arch/arm64/       启动、异常向量、MMU、内存拷贝、自旋锁、定时器
drivers/uart/     PL011 串口驱动
kernel/           内核入口、日志、崩溃诊断、伙伴系统、slab、启动自检
include/          公共内核头文件和架构头文件
platform/raspi3/  平台内存与外设地址定义（由公共头文件引用）
cmake/            裸机 AArch64 CMake 工具链
scripts/          构建、QEMU 启动与启动冒烟测试
.devcontainer/    可复现的 Ubuntu 24.04 构建容器
```

### 启动链路

1. `_start` 从 QEMU 加载地址 `0x80000` 进入，为每个 CPU 建立独立引导栈，并从 EL3/EL2 降到 EL1。
2. CPU0 清零 BSS，安装异常向量表，配置 4 KiB 粒度页表：
   - TTBR0：低地址恒等映射（内核当前执行地址）；
   - TTBR1：`0xffff800000000000` 起的 1 GiB 线性直映射。
3. 打开 MMU 后进入 C 内核：初始化 PL011 串口、伙伴系统、slab 分配器、通用定时器与从核。
4. CPU0 运行内存自检并开启 IRQ，通用定时器每 10 ms 触发一次中断；随后进入空闲循环并周期性打印心跳。

## 构建与运行

先在 WSL 的 Ubuntu 发行版中启动 Docker 守护进程；如果尚未安装，可执行 `sudo apt-get install docker.io`。然后构建本仓库的独立开发镜像：

```bash
cd /mnt/e/Code/Armdax9OS
docker build -f .devcontainer/Dockerfile -t armdax9os-kernel-dev:latest .
```

在容器中编译和启动：

```bash
docker run --rm -v "$PWD:/workspace" -w /workspace armdax9os-kernel-dev:latest \
    bash -lc './scripts/build.sh && ./scripts/test-boot.sh'
```

调试时可进入容器后单独运行：

```bash
./scripts/run-qemu.sh
```

产物位于 `build/kernel8.elf`、`build/kernel8.img` 与 `build/kernel8.map`。`kernel8.elf` 可直接由 QEMU `-kernel` 装载，`kernel8.img` 是裸机镜像。

## 验证标志

启动成功后串口日志应包含：

```text
smp: 4/4 CPUs online, mask=0xf
[TEST] timer: PASS (...)
KERNEL_SELF_TEST: PASS
ArmDax9OS: entering idle loop
KERNEL_ALIVE: ticks=...
```

## 后续方向

- 将恒等映射替换为高半区内核执行，并拆分用户页表；
- 在内存分配器之上实现内核对象、线程与调度器；
- 将 UART 中断、块设备和文件系统接入外设中断框架；
- 在 QEMU 之外验证真实树莓派 3B 的固件启动路径。
