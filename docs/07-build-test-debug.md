# 07. 构建、运行、测试与调试

## 1. 工具链与容器

裸机 AArch64 交叉编译使用 Ubuntu 包 `gcc-aarch64-linux-gnu`（实测 GCC 13.3.0）与 `binutils-aarch64-linux-gnu`。注意：Ubuntu 的 `gcc-arm-none-eabi` 是 32 位 ARM 工具链，不支持 AArch64 的 `-mcmodel=small` 与 AArch64 汇编，不能替代本项目的交叉编译器。

`.devcontainer/Dockerfile` 基于 `ubuntu:24.04`，安装：

- `build-essential`, `cmake`, `ninja-build`
- `gcc-aarch64-linux-gnu`, `binutils-aarch64-linux-gnu`
- `qemu-system-arm`（含 `qemu-system-aarch64`）
- `gdb-multiarch`, `device-tree-compiler`, `python3`, `git`

构建镜像：

```bash
cd /mnt/e/Code/Armdax9OS
docker build -f .devcontainer/Dockerfile -t armdax9os-kernel-dev:latest .
```

WSL 中需要 Docker 守护进程运行。在本次验证环境里使用 `dockerd --host=unix:///var/run/docker.sock`（或 Docker Desktop）启动；如果 `docker info` 报无法连接 socket，先启动/重启 dockerd。

## 2. CMake 构建

```bash
./scripts/build.sh
```

脚本执行：

```bash
cmake -S . -B build -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-baremetal.cmake \
    -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

编译选项（内核与用户 ELF 共用基础集合）：

```text
-ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-pie
-fno-tree-loop-distribute-patterns -mgeneral-regs-only -march=armv8-a
-mcmodel=small -Wall -Wextra -Wno-unused-parameter -O2 -g
```

`-fno-tree-loop-distribute-patterns` 防止 GCC 把引导/内存循环识别成对尚未映射的高地址 `memset/memcpy` 的调用；`-mgeneral-regs-only` 明确内核/用户 ELF 当前不使用 FP/SIMD 寄存器上下文。

### 2.1 构建产物

| 路径 | 说明 |
| --- | --- |
| `build/user_init.elf` | 多段 ELF64 用户镜像（基址 `0x20000000`，RX/RW 分段） |
| `build/user_init.elf` 嵌入内核 | `user_image.S` 由 `configure_file(user/user_image.S.in build/user_image.S)` 生成，`.incbin` 绝对构建路径 |
| `build/kernel8.elf` | 可加载内核 ELF，保留 VMA/LMA、符号与调试信息 |
| `build/kernel8.img` | objcopy raw 镜像（用于 firmware spin-table 路径/QEMU raw 测试） |
| `build/kernel8.map` | 链接映射，用于排查符号/布局 |

旧的 `user_init.bin` raw 用户镜像已移除；内核只使用 ELF 加载器。`add_dependencies(kernel8 user_init.elf)` 与 `OBJECT_DEPENDS` 保证先链接用户 ELF 再汇编 `.incbin`。如果更改了挂载路径，重新运行 CMake 配置以生成新的绝对路径。

## 3. QEMU 运行

### 3.1 快速交互运行

```bash
./scripts/run-qemu.sh
# 或 QEMU_TIMEOUT=5 ./scripts/run-qemu.sh
```

脚本关键参数：

```bash
timeout --foreground "${TIMEOUT}s" qemu-system-aarch64 \
    -M raspi3b -smp 4 -m 1024 \
    -kernel build/kernel8.elf \
    -display none -monitor none -serial stdio -no-reboot
```

超时退出码 124 是预期情况（内核设计为一直运行、无 QEMU 关机调用），脚本把 0/124 视为正常。

### 3.2 ELF 与 raw 镜像差异

- **ELF**：QEMU 按 ELF `p_paddr` 装载并直接从 `_start` 启动四核；实测 `x0=0`。四核都已进入 `_start`，不需要 spin-table 写入口。
- **raw `kernel8.img`**：QEMU raspi3b 先执行内置 boot stub，主核 `x0=0x100`（DTB 地址），其余核由 CPU0 写 0xe0/0xe8/0xf0 的 spin-table 后进入 `_start`；同样能打印 `smp 4/4` 并完成全部测试。`test-boot.sh` 第二个参数可指定内核路径：

```bash
./scripts/test-boot.sh build/kernel8.img build/boot-raw.log
```

## 4. 自动启动测试

```bash
./scripts/test-boot.sh
```

默认 `QEMU_TIMEOUT=8`，日志写到 `build/boot.log`（可用第二参数覆盖）。脚本检查以下标记，全部满足后打印 `BOOT_TEST: PASS`：

| 断言 | 验证内容 |
| --- | --- |
| `smp: 4/4 CPUs online, mask=0xf` | 四核高半区上线并置 online mask |
| `KERNEL_SELF_TEST: PASS` / `[TEST] timer: PASS` | 页分配、slab、100 Hz 定时器自检 |
| `CONSOLE_SERVICE: READY` | EL0 console 服务拿到能力并开始输出 |
| `FS_RPC_TEST: PASS` | fs-client 通过 fs→block 两级 RPC 读写校验 |
| `USERSPACE_SERVICES_TEST: PASS` | init 汇总所有任务状态并通过 console 输出 |
| `entering idle loop` | 至少一个 CPU 已切回 idle 上下文 |
| `preempts=[1-9][0-9]*` | 时间片抢占真实发生 |
| `ipis=[1-9][0-9]*` | Mailbox IPI 真实发送 |
| `reaped=8` | 7 个服务/客户端/worker 子线程 + init 均被回收 |
| `kobjects=4` | 3 个 endpoint + 1 个 console 对象引用归零并释放 |
| `KERNEL_ALIVE` | 定时器 tick 驱动 idle 心跳持续输出 |

`test-boot.sh` 对 ELF/raw 都适用；当前构建结果两种镜像均 `BOOT_TEST: PASS`。

## 5. 如何阅读启动日志

正常日志顺序大致如下：

```text
ArmDax9OS bootstrap: CPU0 at EL1
mmu: identity map + direct map ...          # 打开 MMU
mm: image ends at ... metadata ... pool ...
timer: 62500000 Hz counter, 100 Hz per-CPU ticks ...
smp: 4/4 CPUs online, mask=0xf
[TEST] pages/slab/timer ...
KERNEL_SELF_TEST: PASS
KERNEL_ALIVE ticks=... online=0xf           # 调度器启动前首次
microkernel: ELF64 init loaded at entry 0x20000000, tid=1
microkernel: delegated console capability to EL0 init
microkernel: CPUx entering idle loop
CONSOLE_SERVICE: READY
[init] console endpoint ready
[block] service online / [fs] service online
[busy] worker done cpu=...
[init] started console, block, fs, client and 3 workers
[fs-client] file 1 readback verified (128 bytes)
[fs-client] file 2 readback verified (64 bytes)
FS_RPC_TEST: PASS
[fs] service stopped
[block] service stopped
USERSPACE_SERVICES_TEST: PASS
[console] service stopped
microkernel: reaped 1 zombie threads (total=8)
KERNEL_ALIVE ticks=... cpu=... preempts=... ipis=... reaped=8 kobjects=4 online=0xf
```

心跳字段解释：

- `ticks`：四核原子累加的全局 100 Hz tick 数；
- `cpu`：打印该心跳的空闲 CPU；
- `preempts`：`scheduler_preempt_from_irq` 真正切换的次数；
- `ipis`：Mailbox IPI 发送次数；
- `reaped`：累计销毁的用户线程数（含 WAIT 回收和 idle 自动回收）；
- `kobjects`：累计销毁的 kobject 数（endpoint + console）；
- `online`：CPU 在线位图，正常应为 `0xf`。

注意各 CPU 独立打印心跳，因此同一秒可能看到多行不同 `cpu=`；只要最终值一致即可。

## 6. 自检与内核断言

### 6.1 启动自检

`kernel/init_tests.c` 在 EL0 启动前运行，详细项见 02 文档。自检失败打印 `[TEST] ... FAIL` 和 `KERNEL_SELF_TEST: FAIL`，但仍进入诊断模式；测试脚本会因此无法得到 PASS。

### 6.2 `BUG_ON/BUG/panic`

- `BUG_ON(cond)` / `BUG(fmt,...)` 打印文件、行号与表达式后 `panic`；
- `panic` 关闭本 CPU IRQ，打印 CPU 与格式化消息，然后 `arch_halt()` WFI 永久停机；
- 未处理异常由 `trap_handler` 打印 `[FATAL]` 向量/ESR/EC/ISS/FAR/ELR/SPSR 和全部寄存器，再调用 panic。

常见 ESR 编码：

- `EC=0x15`：SVC64（系统调用，由 `do_syscall` 分发）；
- `EC=0x25`：Data Abort；查看 FAR 判断是用户地址翻译还是内核/MMIO 访问；
- `EC=0x20/0x21`：指令中止；
- `EC=0x24`：数据中止同 EL 的 translation fault（DFSC 低 6 位可区分页表级别）。

## 7. 调试手段

### 7.1 最小化复现

```bash
docker run --rm -v "$PWD:/workspace" -w /workspace armdax9os-kernel-dev:latest \
    bash -lc 'rm -rf build && ./scripts/build.sh && QEMU_TIMEOUT=3 ./scripts/test-boot.sh'
```

只关注前几行时用 `head`；完整测试必须检查 `BOOT_TEST: PASS` 而不是依赖 `head` 的退出码。

### 7.2 QEMU 执行跟踪

```bash
qemu-system-aarch64 -M raspi3b -smp 4 -m 1024 \
    -kernel build/kernel8.elf -display none -monitor none \
    -serial file:/tmp/serial.txt -no-reboot \
    -d guest_errors,in_asm,int -D build/qemu-debug.log
```

查看 `IN: <symbol>`、`Taking exception`、`Exception return from ...`。常用过滤：

```bash
grep -E '^IN: |Taking exception|Exception return' build/qemu-debug.log | tail -80
```

### 7.3 GDB stub（可选）

QEMU 可用 `-s -S` 开启 gdbstub，然后在容器内用 `gdb-multiarch build/kernel8.elf`，`target remote :1234`，`layout src` 查看高半区符号（内核符号按高 VMA 链接；低地址引导符号在 `boot` 段）。断点应打在 EL1 物理地址映射后；实际排错中更常用的是日志与 QEMU trace。

### 7.4 常用定位点

| 现象 | 优先检查 |
| --- | --- |
| 无任何日志 | 串口是否 `-serial stdio`；低地址 `_start`/MMU/TTBR 配置；`kernel8.elf` entry=0x80000 |
| 卡在 `entering EL0 scheduler` | 异常向量/SP_EL1/ELF 映射权限；QEMU trace 查看是否进入 `vec_el0_sync` |
| EL1 Data Abort FAR=`0x3f...` | MMIO 未使用 `phys_to_virt()`；TTBR0 已切用户页表 |
| 用户 rodata 字符串打印为空 | `copy_from_user` 范围/权限；`aspace_translate` ELF 段映射 |
| `preempts=0` 但任务多于 4 | EL0 IRQ 返回路径是否调用 `scheduler_preempt_from_irq`；定时器 `need_resched` |
| `ipis=0` 且唤醒慢 | Mailbox control 是否用 0x50；目标 `idle_waiting`/`mbox0` |
| `reaped`/`kobjects` 不到预期 | 是否有服务未退出、CAP 引用未释放、WAIT 遗漏、异常路径泄漏 |

## 8. 日志格式化约定

内核不使用 newlib `printf`，`kernel/printf.c` 的 `vkprintf` 自定义语义：

- `%l`/`%ll` 的 `d/u/x/X` 在本内核 ILP32 裸机 ABI 下消费 **64 位**整数（`u64/s64`）；这是为匹配代码库统一使用 `%lu/%lx` 打印 u64 的约定；
- 不带 `l` 的 `u/x/X` 消费 32 位无符号，`d/i` 消费 32 位有符号；
- `%z` 消费原生 `size_t`（当前 `unsigned long` 32 位）；
- `%p` 输出 `0x` + 16 位十六进制零填充；支持 `-`/`0`/宽度；
- 不支持浮点、`%n`、精度（`.N`）。

用户代码没有 libc，`user/main.c` 自己实现 `string_length`、数字转十进制缓冲、消息填充与 syscall 内联封装。

## 9. 扩展开发检查表

### 9.1 新增系统调用

1. 在 `include/kernel/syscall.h` 分配未用号与错误码约定；
2. `kernel/syscall.c::do_syscall` 添加 case，读取 `regs->x[n]`；
3. 能力和用户指针在访问对象/复制缓冲前完成校验；
4. 涉及线程状态的修改必须持 `scheduler_lock`（用 `spin_lock_irqsave` 保存 IRQ flags）；
5. 更新用户封装、文档与 `scripts/test-boot.sh` 断言；
6. 在 WSL Docker 容器中干净重编并同时测试 ELF/raw。

### 9.2 新增用户任务

按 [06-user-services.md](06-user-services.md) 第 10 节：先写不返回的入口函数（自身 `SYS_THREAD_EXIT`），在 init 创建 endpoint、SUSPENDED 时授最小能力、启动、定义 QUIT/清理。若修改了最终 reaped/kobjects 数量，同步更新测试脚本。

### 9.3 构建与 Git 工作流

当前仓库分支经合并后 `main` 包含 M1-M7。每次改代码后的固定流程：

1. 在功能分支修改并提交；
2. 推送到 GitHub 备份；
3. 在 WSL Docker 容器 `/workspace` 中从干净 `build/` 编译并运行 `scripts/test-boot.sh`；
4. 验证 ELF 与 `kernel8.img`；
5. 如需合并，`git switch main && git merge --no-ff <feature-branch> && git push origin main`。

`build/` 被 `.gitignore` 忽略，不应提交。

## 10. 常见问题

- **`docker build` 上下文过大/旧工具链**：`.dockerignore` 已排除旧 `src/*.xz`、`docs` 等；Dockerfile 只安装 Ubuntu 官方交叉工具链。旧的 `scripts/gcc.bash`/`setup-toolchain.sh` 与 `src/` 归档已从当前树清理，不要再按早期文档手工构建 GCC。
- **“no work to do”但源码已改**：Windows/NTFS 挂载时间戳分辨率导致增量判断异常；用 `rm -rf build` 全量重编。
- **容器里生成 `user_image.S` 的路径**：`configure_file` 写入构建时绝对路径；只要按 `-v "$PWD:/workspace" -w /workspace` 运行即可。换挂载路径务必重新运行 CMake configure。
- **测试只看到末尾半行 `online=0x`**：timeout 在心跳打印中途终止 QEMU 所致，不影响之前完整行的断言；如需干净日志可设较长 `QEMU_TIMEOUT`。
- **panic 后 QEMU 不退出**：真实内核停机循环是设计行为；测试依赖 `timeout` 结束。出现 `FATAL/PANIC` 应视为失败并检查日志。

## 11. 当前验证基线

- 容器：Ubuntu 24.04，GCC 13.3.0，QEMU 8.2.2
- 启动测试：`kernel8.elf` 与 `kernel8.img` 均 `BOOT_TEST: PASS`
- 最近一次 ELF 关键计数：`preempts=6 ipis=45 reaped=8 kobjects=4 online=0xf`（每次调度不同，非零即可）
- 裸机镜像关键计数示例：`preempts=3 ipis=43 reaped=8 kobjects=4 online=0xf`
- 自检：pages PASS（free=245758，idle TCB slab 占 1 页）、slab PASS（10 种大小）、timer PASS（10 ticks, unhandled=0）
