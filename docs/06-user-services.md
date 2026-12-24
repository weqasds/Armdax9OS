# 06. EL0 用户态服务与协议

## 1. init 镜像与约定

`user/main.c` 与 `user/entry.S` 链接成一个 ELF64 文件 `build/user_init.elf`（基址 `0x20000000`），由内核嵌入并用 ELF 加载器加载到 init 的地址空间。该 ELF 同时包含所有服务/客户端代码与只读字符串、私有 `.data/.bss`。

`_start` 调用 `user_main(role)`；内核启动 init 时 `x0=0`，进入 `init_main()`。`init_main` 使用 `SYS_THREAD_SPAWN(entry,arg)` 创建的子线程直接以对应函数地址为 ELR、`x0=arg` 启动，每个子线程拥有克隆后的独立地址空间与清零栈。

初始化宏与固定槽位（`user/main.c`）：

```c
#define IPC_WORDS 32
#define CAP_SLOT_CONSOLE_DEV 15   // init 从内核获得的控制台设备能力
#define SLOT_SERVICE 1            // 服务端/客户端业务 endpoint
#define SLOT_CONSOLE_LOG 2        // 子线程的 console endpoint（发日志）
#define SLOT_CONSOLE_DEV 1        // console 服务自己的设备能力槽
#define SLOT_BLOCK_CLIENT 3       // fs 服务调用 block 服务的槽
```

## 2. 权限矩阵

init 启动时能力空间只有槽 15（内核授予的 console 对象）。它通过 `SYS_ENDPOINT_CREATE` 顺序得到空闲槽 0、1、2：

| 槽 | init 持有 | 创建者引用转移自 |
| --- | --- | --- |
| 0 | console endpoint，SEND+RECV | `SYS_ENDPOINT_CREATE` |
| 1 | block endpoint，SEND+RECV | `SYS_ENDPOINT_CREATE` |
| 2 | fs endpoint，SEND+RECV | `SYS_ENDPOINT_CREATE` |
| 15 | console 设备对象，CAP_RIGHT_CONSOLE | 内核 `kobject_init` + `thread_grant_cap` |

init 启动每个子线程前用 `SYS_CAP_GRANT` 分配其最小权限：

| 子任务 | 入口函数 | 能力槽 | 权限 |
| --- | --- | --- | --- |
| console 服务 | `console_service_main` | 1=console 设备；2=console endpoint | `CAP_RIGHT_CONSOLE`；`CAP_RIGHT_RECV` |
| block 服务 | `block_service_main` | 1=block endpoint；2=console endpoint | `SEND|RECV`；`SEND` |
| fs 服务 | `fs_service_main` | 1=fs endpoint；2=console endpoint；3=block endpoint | `SEND|RECV`；`SEND`；`SEND|RECV` |
| fs-client | `fs_client_main` | 1=fs endpoint；2=console endpoint | `SEND|RECV`；`SEND` |
| busy worker×3 | `busy_worker_main` | 2=console endpoint | `SEND` |

只有 console 服务持 `CAP_RIGHT_CONSOLE`。fs-client 在开始时用槽 2（实际是 endpoint）调用 `SYS_CONSOLE_WRITE`，内核返回 `KERR_PERM`，用于验证控制台访问确实受能力对象类型与权限位保护。

## 3. init 启动顺序

```text
init_main:
  1. 创建 console_ep(slot0), block_ep(slot1), fs_ep(slot2)
  2. spawn console 服务(tid=console_tid)
       grant: 15→1 CONSOLE, console_ep→2 RECV
       start(console_tid)
  3. 用 console_ep 发日志 "[init] console endpoint ready"
  4. spawn block 服务 -> grant block_ep→1 SEND|RECV, console_ep→2 SEND -> start
  5. spawn fs 服务    -> grant fs_ep→1 SEND|RECV, console_ep→2 SEND, block_ep→3 SEND|RECV -> start
  6. 依次 spawn 3 个 busy worker -> 各 grant console_ep→2 SEND -> start
  7. spawn fs-client -> grant fs_ep→1 SEND|RECV, console_ep→2 SEND -> start
  8. 用 console_ep 发 "[init] started console, block, fs, client and 3 workers"
  9. WAIT client, WAIT 3 个 busy worker
 10. 向 fs_ep 发送 FS_QUIT，WAIT fs_tid
 11. 向 block_ep 发送 BLK_QUIT，WAIT block_tid
 12. 用 console_ep 发 "USERSPACE_SERVICES_TEST: PASS/FAIL"
 13. 向 console_ep 发送 CONSOLE_QUIT，WAIT console_tid
 14. REVOKE 槽 0/1/2/15；SYS_THREAD_EXIT(ok?0:1)
```

任何一步失败会让 `ok=0`，但仍在可能情况下继续完成有序清理，以便内核回收资源。

### 3.1 启动/日志时序

console 服务必须先启动并进入接收循环，其他线程才能发送日志。由于 endpoint 的发送者会在没有接收者时阻塞，即使某任务比 console 服务早到达发送点也不会丢消息；console 服务一旦 `SYS_IPC_RECV` 就会唤醒队首发送者并打印其消息。console 服务自己用直接 `SYS_CONSOLE_WRITE` 输出 `CONSOLE_SERVICE: READY` 和 stopped 两行，不经过 IPC，避免自引用死锁。

## 4. Console 服务协议

console 使用单一 endpoint，多发送者、一个接收者，无回复消息。

| 消息字 | LOG（op=1） | QUIT（op=2） |
| --- | --- | --- |
| `word[0]` | `1 (CONSOLE_LOG)` | `2 (CONSOLE_QUIT)` |
| `word[1]` | 字节长度 len (`<=200`) | 0 |
| `word[2..]` | len 字节文本（最多 200 B） | 忽略 |

- 发送者：`console_log_send(slot,text,len)` 把栈上 `message[32]` 清零，填 op/len，把文本逐字节拷到 `(char*)&message[2]`，`SYS_IPC_SEND(slot,message)`。因为消息复制是 256 B 固定大小，用户栈数组必须至少 32 个 u64。
- 服务端：`SYS_IPC_RECV(2,message)` 后检查 `word0`；`CONSOLE_LOG` 以 `(char*)&message[2]`、`message[1]` 调用 `SYS_CONSOLE_WRITE(1,...)`；`CONSOLE_QUIT` 退出循环并打印停止行，退出码 0。
- `console_log_kv(slot,label,value)` 在栈上拼 label + 十进制值 + `\n` 再发送，用于 CPU 编号等动态日志。
- 内核后端 `SYS_CONSOLE_WRITE` 最长 256 B，要求槽对象 `KOBJ_CONSOLE`、权限 `CAP_RIGHT_CONSOLE`，复制前校验能力，复制后用 `console_write` 的串口锁整行输出。

## 5. Block 服务协议

block endpoint 只有两个参与者：block 服务（槽 1）与 fs 服务（槽 3）。单线程顺序 RPC，避免多个客户端同时占用同一请求/回复通道。

消息 32 个 u64：

| word | 请求 | 回复 |
| --- | --- | --- |
| 0 | `1=BLK_READ`, `2=BLK_WRITE`, `3=BLK_QUIT` | 原 op 或 quit |
| 1 | sector `0..7` | sector |
| 2 | 0（忽略） | `0` 成功；`(u64)-1` 失败（非法 sector/op） |
| 8..23 | WRITE 时 16 个 u64 = 128 字节数据 | READ 时 16 个 u64 = 128 字节扇区数据 |

服务内部 `static u64 block_disk[8][16]` 位于其 `.bss`，随克隆 aspace 初始化为零。RPC 流程：

```text
fs 服务: SYS_IPC_SEND(block_slot, req) -> 阻塞直到 block 收到
block  : SYS_IPC_RECV -> 执行 disk[sec] 拷贝 -> SYS_IPC_SEND(reply)
fs     : SYS_IPC_RECV(block_slot, reply)
```

若 fs 发完请求后尚未调用 recv，block 的发送会阻塞在 `send_waiters`；fs 随后 recv 会弹出 block 请求并唤醒，因此两种相对调度顺序都成立。没有第三个任务向 block endpoint 发送，故不会出现单 endpoint 上请求/回复交错。

## 6. FS 服务协议

fs 服务内部（私有 `.bss/.data`）：

```c
struct fs_inode { u64 used; u64 sector; u64 size; };
static struct fs_inode fs_inodes[4];
static u64 fs_next_sector = 1;      // sector 0 保留，1..7 供文件数据使用
```

fs endpoint 的参与者：fs 服务（recv/send 槽 1）、fs-client（槽 1）、init（槽 2 用于最终 QUIT；init 只在 client 完成后才发送 quit，因此无并发 RPC）。消息：

| word | CREATE(1) | WRITE(2) | READ(3) | QUIT(4) |
| --- | --- | --- | --- | --- |
| 0 | 1 | 2 | 3 | 4 |
| 1 | id 0..3 | id 0..3 | id 0..3 | 0 |
| 2 | 忽略 | 写入 size（≤128） | 忽略 | 0 |
| 3 | 回复：忽略 | 回复：忽略 | 回复：size | 0 |
| 8..23 | — | 输入：16 个 u64（128B） | 回复：16 个 u64（从 block READ 取回） | — |
| 回复 word[2] | 0 成功 / -1 失败 | 0 / -1（block 失败或非法） | 0 / -1 | — |

语义：

- **CREATE(id)**：`id<4`、`used==0`、`fs_next_sector<8` 时分配 `sector=fs_next_sector++`、`used=1,size=0`，否则 status=-1。
- **WRITE(id,size,data)**：要求 inode used、`size<=128`；构造 `BLK_WRITE(sector,data[8..23])` 发到 block 槽 3；block 回复 status=0 后写入 `fs_inodes[id].size=size` 并回复 fs 客户端 0，否则 -1。
- **READ(id)**：要求 used；构造 `BLK_READ(sector)` 到 block 槽 3；block 成功后把其 reply `word[8..23]` 拷贝到 fs 回复、`word[3]=inode.size`、status=0；否则 -1。
- **QUIT**：通过 console 槽 2 输出 `[fs] service stopped` 后退出码 0。

由于 fs 服务不缓存数据区，READ 的数据必须由 block 服务从 `block_disk` 返回；若 block 服务未正确保存扇区，校验会失败，这使 M7 测试真正覆盖了两级服务 RPC。

## 7. fs-client 测试内容

`fs_client_main`：

1. 用 console 槽 2 发 `[fs-client] online`。
2. 以 console 槽 2 调 `SYS_CONSOLE_WRITE`，期望返回 `KERR_PERM`。
3. **file 1**：`FS_CREATE(id=1)`；`FS_WRITE(id=1,size=128)`，数据为 16 个 `0x1111000000000000 + i*0x0102030405060708` 的 u64；`FS_READ(id=1)`，要求 status=0、size=128 且 16 个 word 全部匹配；成功则日志 `[fs-client] file 1 readback verified (128 bytes)`。
4. **file 2**：`FS_CREATE(id=2)`；`FS_WRITE(id=2,size=64)`，8 个 `0x2222000000000000 + i*0x1020304050607080`；`FS_READ(id=2)` 校验 size=64 与前 8 个 word；成功日志 `[fs-client] file 2 readback verified (64 bytes)`。
5. 汇总输出 `FS_RPC_TEST: PASS` 或 `FAIL`，退出码 0/1。

注意 `FS_WRITE` 固定发送整个 16-word 数据区；size 只记录逻辑长度，不放宽 128 字节上限。file 1 用 sector 1、file 2 用 sector 2。

## 8. Busy worker 与抢占验证

init 启动 3 个 `busy_worker_main(arg)`，每个执行 2,000,000 次带 `volatile` 状态的 LCG 乘法加法循环（纯用户态，无系统调用），然后通过 console 槽 2 输出 `[busy] worker done cpu=<SYS_GET_CPU>` 并退出码 0。

服务、client、workers 与 init 总数超过 4 个可运行实体；部分 worker 在各 CPU 上持续占用时间片，其他任务的 IPC 唤醒需要定时器抢占或被分配到空闲/窃取 CPU 才能继续。心跳中的 `preempts>0` 与 `ipis>0` 是这一路径的观测指标；M7 测试不需要假的忙等 spinner 就能覆盖抢占与工作窃取。

## 9. 有序停机与资源计数

停机会按下列顺序消除所有引用：

1. client 已退出并被 init WAIT 回收（其 fs/console 能力引用已释放）；
2. busy workers 已退出并被 WAIT 回收；
3. init 发 `FS_QUIT`，fs 服务打印停止日志并退出；init WAIT 回收 fs（释放 fs、console、block 能力引用）；
4. init 发 `BLK_QUIT`，block 服务打印停止日志并退出；init WAIT 回收 block（释放 block、console 引用）；
5. init 经 console endpoint 打印 `USERSPACE_SERVICES_TEST: PASS`；
6. init 发 `CONSOLE_QUIT`，console 服务打印停止日志并退出；init WAIT 回收 console（释放 console_dev、console_ep 引用）；
7. init 撤销自己的槽 0/1/2/15，3 个 endpoint 与 1 个 console 对象最后一个引用释放，`kobjects=4`；
8. init 退出，parent=NULL，进入 zombie_list，由 idle CPU 自动回收，`reaped=8`。

最终稳定状态：所有用户线程已退出，没有 runqueue 任务，四核进入 idle；定时器 IRQ 与心跳继续。由于每 2 秒各 CPU 都会打印心跳，测试在 8 秒超时前能看到 `reaped=8 kobjects=4`。

## 10. 新增一个 EL0 服务的步骤

1. 在 `user/main.c` 写 `service_main(u64 arg)`，约定消息布局，用常量槽号 `SLOT_SERVICE`/`SLOT_CONSOLE_LOG` 收发。
2. 在 `init_main` 用 `SYS_ENDPOINT_CREATE` 分配 endpoint，记录返回槽位。
3. `SYS_THREAD_SPAWN((u64)service_main,arg)`；在子线程仍 SUSPENDED 时用 `SYS_CAP_GRANT` 将其所需 endpoint/设备能力装到约定槽；最后 `SYS_THREAD_START(tid)`。
4. 若需要服务日志，授予 console endpoint 的 `CAP_RIGHT_SEND` 到子线程槽 2；不要给普通客户端 `CAP_RIGHT_CONSOLE`。
5. 设计单向 QUIT 消息和同步 RPC 的单一客户端约束，或扩展 endpoint 以支持多客户端会话。
6. init 在所有客户端完成后发 QUIT、WAIT 并撤销自己持有的临时能力；更新 `scripts/test-boot.sh` 断言与心跳 expected `reaped/kobjects` 数。

不要从已启动子线程的父线程并发修改其 CSpace；当前能力表不为此类并发写提供锁外保护。
