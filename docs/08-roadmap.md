# 08. 里程碑、限制与后续方向

## 1. 已完成里程碑

| 里程碑 | 内容 | 关键验证 |
| --- | --- | --- |
| M1 | 低/高地址引导、MMU、伙伴/slab、PL011、异常、本地定时器、四核上线 | `KERNEL_SELF_TEST: PASS`，四核 mask=0xf |
| M2 | 用户地址空间、能力槽、同步 IPC、最小 EL0 用户测试 | 早期 ping/pong 4 轮；M5 后由 M7 覆盖 |
| M3 | 四核抢占、每 CPU 本地定时器、能力撤销、串口锁 | 抢占压力测试 `preempts>0`，任务跨核迁移 |
| M4 | zombie/页表/物理页/内核栈/TCB 回收、kobject 引用计数、能力复制 | 回收后 `reaped=4`、`kobjects=2`（当时测试规模） |
| M5 | ELF64 加载、地址空间克隆、endpoint 创建、线程派生/启动/等待、父子能力委派、console 能力 | `THREAD_API_TEST: PASS`（当时测试），随后被 M7 多服务替代 |
| M6 | 每 CPU runqueue、工作窃取、Mailbox IPI 唤醒 | `ipis>0`，等待队列无丢失唤醒 |
| M7 | EL0 console/block/fs 服务、fs-client RPC、3 busy workers、有序停机 | `CONSOLE_SERVICE: READY`、`FS_RPC_TEST: PASS`、`USERSPACE_SERVICES_TEST: PASS`、`reaped=8`、`kobjects=4`、`preempts>0`、`ipis>0` |

当前 `scripts/test-boot.sh` 的断言对应最终 M7 状态，不保留历史 M2-M5 测试的旧断言；历史测试代码在 git 提交历史中可查。

## 2. 当前限制（如实记录）

### 2.1 调度

- `scheduler_lock` 是覆盖所有 CPU 队列、线程状态、等待队列、能力表和 kobject 的全局锁，且跨 `cpu_switch_to()` 持有。它解决了第一版多核正确性，但切换路径串行化；高并发/实时负载下会成为瓶颈。
- 每 CPU 队列已有负载选择和窃取，但新线程/唤醒目标选择是简单负载估计，不含 NUMA/缓存亲和性；没有 IPI 负载均衡广播。
- 只有 EL0 返回路径可被定时器抢占；内核态无抢占（显式阻塞/退出才让出）。处于长时间内核循环（例如长串口打印）会推迟切换。
- 无等待队列超时、取消、优先级、实时调度或 `SYS_YIELD` 的公平时间片配额。

### 2.2 能力与线程对象

- `KOBJ_THREAD` 目前仅枚举，没有实例化为可传递 capability；`SYS_CAP_GRANT` 通过父子关系统一校验，且只能在子线程 `THREAD_SUSPENDED` 时授权。
- 没有 `SYS_CAP_GRANT` 给非父子或运行中线程，也没有句柄复制到其他进程的跨地址空间对象表。
- 能力表顶层固定 16 槽，没有动态扩展或代际（generation）防护；槽位复用依赖线程自身不并发错误使用旧索引。

### 2.3 内存与资源

- slab 分配器只从伙伴系统取页，不把空 slab 页归还伙伴系统；长期运行会保留少量缓存页。
- 地址空间克隆失败路径直接返回，已分配的部分页/表可能泄漏（当前测试规模小，未触发）。
- 用户地址空间固定只有 ELF 段与单页栈，无按需分页、`mmap`、共享内存内存对象、COW。
- 物理 RAM 固定窗口最高 `0x3d000000`（假设 1 GiB RAM、预留 top 32 MiB GPU），不支持动态内存映射解析。

### 2.4 设备与服务

- 普通用户输出已通过 EL0 console 服务，但底层仍由内核 `SYS_CONSOLE_WRITE` 轮询 PL011；UART MMIO 尚未作为设备内存能力直接交给 EL0 驱动。
- block 设备与 fs 服务是纯内存演示：8×128 B 扇区、4 个固定 inode，无持久化、无并发多客户端会话、无 block 设备中断/DMA。
- IPC 消息固定 32×u64（256 B），限制大块数据传输；无共享内存 IPC 或零拷贝。
- 无进程/线程信号、fault 处理到用户态、文件权限与安全审计；未处理 EL0 除 SVC 外的合法异常（会 panic）。

### 2.5 平台

- 只在 QEMU `raspi3b`（TCG、4 vCPU、1 GiB）验证；真实树莓派 3B 的固件/启动顺序、cache/TLB 维护、外设差异尚未实测。
- 当前 ELF/raw 镜像均在物理 0x80000 加载；没有 SD 卡 FAT/bootcode 配置，也没有设备树解析（固定 BCM2837 地址）。

## 3. 建议的后续迭代

### 阶段 N1 — 每 CPU 锁与可扩展调度

- 将 runqueue/线程状态拆为每 CPU 锁 + 精细对象锁，缩短持锁路径；设计与验证唤醒/迁移的锁顺序。
- 加入 need-resched IPI 广播、CPU 亲和性 mask、时间片耗尽统计和优先级。
- 为 EL1 内核路径提供显式 `cond_resched` 检查点，避免长内核操作独占 CPU。

### 阶段 N2 — 完整线程对象与能力空间

- 实例化 `KOBJ_THREAD`，让 `SYS_CAP_GRANT` 接收目标线程能力句柄而不是裸 tid，解除父子启动前限制。
- CSpace 支持动态扩展、代际标签、撤销传播（revocation tree）；加入 `cap_copy` 到子槽和权限降级审计。
- 用户可创建/销毁/等待 worker；加入 fault 转交用户态 fault 处理器。

### 阶段 N3 — 设备驱动 EL0 化与持久服务

- 把 UART MMIO 页封装为设备内存能力并映射到 console/驱动服务 EL0 页表；内核只保留早期串口与 panic 输出。
- 引入 block 设备服务（DMA/中断或简化邮箱）、持久化文件系统、命名服务（路径解析与挂载由用户态完成）。
- 将 IPC 扩展为共享内存对象 + 小控制消息，实现零拷贝大块传输与超时/select。

### 阶段 N4 — 加载器与工具链

- 支持嵌入多 ELF 的 initramfs，按文件名查找并加载；增加 ELF 程序头校验、非对齐段处理、动态段拒绝/处理。
- 增加自动化 CI（容器内干净构建 + QEMU smoke test）、静态分析、内核单元测试与用户态 syscall fuzz。
- 进行真实树莓派 3B 的 cache/TLB 清理、固件启动与串口/定时器校准验证。

## 4. 文档维护约定

- 新增系统调用/能力权限/消息协议时同步更新 `docs/05`、`docs/06` 与本表；
- 里程碑完成时更新 `README.md`、`docs/01` 和 `docs/07` 的验证基线；
- `docs/archive/` 只保留历史资料，不在当前阅读路径中；如与现行实现冲突，以代码与主文档为准。
