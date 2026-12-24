# 05. 能力、对象、同步 IPC 与系统调用

## 1. 内核对象模型

`include/kernel/object.h`：

```c
enum kobject_type { KOBJ_NONE, KOBJ_ENDPOINT, KOBJ_THREAD, KOBJ_CONSOLE };
struct kobject { enum kobject_type type; u32 refcount; };
struct capability { struct kobject *object; u32 rights; };
struct console_object { struct kobject object; };
```

- `KOBJ_ENDPOINT`：`struct endpoint` 的首成员是 `kobject`，可直接从对象指针转换为 endpoint。
- `KOBJ_CONSOLE`：唯一的控制台后端能力对象，由内核启动时 `kzalloc` 分配；用户只有 `CAP_RIGHT_CONSOLE` 才能调用 `SYS_CONSOLE_WRITE`。
- `KOBJ_THREAD` 为预留枚举，尚未实现线程对象能力；线程控制目前通过父子关系校验，而不是 thread capability。

## 2. 能力空间（CSpace）

每线程固定 `CAP_MAX_SLOTS=16` 个槽：

| 权限位 | 值 | 含义 |
| --- | --- | --- |
| `CAP_RIGHT_SEND` | `1<<0` | 可向 endpoint 发送消息 |
| `CAP_RIGHT_RECV` | `1<<1` | 可从 endpoint 接收消息 |
| `CAP_RIGHT_CONSOLE` | `1<<2` | 可向 console 设备写入 |

槽索引就是用户系统调用传入的 handle；对象地址永远不进入用户 ABI。当前 M7 的典型分布：

- init：槽 15 = `console_object`（内核启动授予），槽 0/1/2 = 自建的 console/block/fs endpoint；
- 子线程启动前由父线程 `SYS_CAP_GRANT` 填入槽；子线程启动后独占自己的 CSpace，父线程不能再改它（`CAP_GRANT` 要求目标 `THREAD_SUSPENDED`）。

### 2.1 对象引用计数与销毁

`kobject_get()/kobject_put()` 在 `kernel/ipc.c`，调用者必须持 `scheduler_lock`（初始化对象时除外）：

```text
endpoint_create: ref=1（创建者引用）
   -> thread_grant_cap / CAP_COPY / CAP_GRANT: ref++
   -> CAP_REVOKE / 覆盖槽位 / thread_destroy_locked: ref--
   -> ref==0:
        ENDPOINT: BUG_ON(发送/接收等待队列非空) -> kfree -> kobject_destroyed++
        CONSOLE : kfree -> kobject_destroyed++
```

`thread_endpoint_create()` 把 `endpoint_create()` 的初始引用直接转交给当前线程第一个空闲槽，不额外 `get`；失败则 `put` 释放。`SYS_CAP_COPY` 在 `dst!=src` 时先 `get(new)` 再 `put(old)`，避免目标槽原本持有同一对象时的释放顺序问题；`dst==src` 只缩小/调整权限，不改变引用计数。

`kobject_destroyed_count()` 被内核心跳打印为 `kobjects=...`。M7 收尾后应为 3 个 endpoint + 1 个 console = 4。

## 3. Endpoint 与同步 IPC

### 3.1 数据结构

```c
struct ipc_message { u64 words[32]; };        // 256 bytes
struct endpoint {
    struct kobject object;
    struct list_head send_waiters;            // 等待接收者取走消息的线程
    struct list_head recv_waiters;            // 等待发送者投递消息的线程
};
```

每个线程 TCB 中有一个 `ipc_message` 内核缓冲，用于暂存“发送中/刚收到但尚未复制到用户”的同步消息。消息固定 256 字节，不按长度复制，避免可变长度缓冲管理；发送/接收用户指针由系统调用层校验并复制。

### 3.2 同步会合算法

`ipc_send(sender, endpoint, msg)`（调用者已先把 `msg` 从用户复制到内核）：

1. `sender->ipc_message = *msg`；
2. 若 `recv_waiters` 非空：弹出第一个接收者 `receiver`，把 `msg` 复制到 `receiver->ipc_message`，`thread_make_runnable_locked(receiver)`，解锁返回 0（发送者不阻塞）；
3. 否则 `sender->state=THREAD_BLOCKED`，加入 `send_waiters`，`schedule_locked(flags)`；当接收者取走消息后发送者被唤醒，返回 0。

`ipc_recv(receiver, endpoint, out)`：

1. 若 `send_waiters` 非空：弹出 `sender`，`*out=sender->ipc_message`，`thread_make_runnable_locked(sender)`，解锁返回 0；
2. 否则 `receiver->state=THREAD_BLOCKED`，加入 `recv_waiters`，`schedule_locked(flags)`；发送者投递后把消息复制到 `receiver->ipc_message` 并唤醒它。被恢复后 `*out=receiver->ipc_message` 返回。

所有队列操作、状态转换与唤醒都在同一把 `scheduler_lock` 下完成，所以“发送者入队/接收者检查”不会丢事件；“验证线程被唤醒后已经不在原 CPU 执行”由调度器跨切换持锁保证（见 03/04 文档）。

### 3.3 用户消息复制

系统调用层：

```c
case SYS_IPC_SEND:
    endpoint = resolve_endpoint(thread, x0, CAP_RIGHT_SEND);
    copy_from_user(thread->aspace, &msg, x1, sizeof(msg));  // 256 B
    return ipc_send(thread, endpoint, &msg);
case SYS_IPC_RECV:
    endpoint = resolve_endpoint(thread, x0, CAP_RIGHT_RECV);
    result = ipc_recv(thread, endpoint, &msg);              // 可阻塞
    copy_to_user(thread->aspace, x1, &msg, sizeof(msg));    // 仅栈可写
```

复制按页遍历页表、通过高半区直映射 `memcpy`，不直接解引用用户虚拟地址；`copy_to_user` 只允许栈页，`copy_from_user` 可读取 ELF 图像/栈。错误分别返回 `KERR_EFAULT`/`KERR_PERM`/`KERR_INVAL`（见下文负数约定）。

### 3.4 协议约定（用户层）

32 个 `u64` 内部布局由服务自行约定；当前：

- console：`word0=1(LOG)/2(QUIT)`，`word1=len`，`word2..` 为最多 200 字节负载；
- block：`word0=1 READ/2 WRITE/3 QUIT`，`word1=sector(0..7)`，`word2=status`，`word8..23` 为 128 字节数据；
- fs：`word0=1 CREATE/2 WRITE/3 READ/4 QUIT`，`word1=inode id`，`word2=size/status`，`word3=reply size`，`word8..23` 为 128 字节数据。

详见 [06-user-services.md](06-user-services.md)。

## 4. 系统调用 ABI

EL0 执行 `svc #0`，号在 `x8`，参数在 `x0..x4`，返回值写入保存帧的 `x0` 并恢复给用户。错误使用小负数：

```text
KERR_INVAL   -1    参数/槽位/状态无效
KERR_PERM    -2    权限不足或权限子集不满足
KERR_EFAULT  -3    用户缓冲区校验/页表翻译失败
KERR_NOSYS   -4    未实现调用号
```

| 号 | 名称 | 参数（x0..） | 返回/语义 |
| --- | --- | --- | --- |
| 2 | `SYS_YIELD` | 无 | 主动让出，成功返回 0 |
| 3 | `SYS_IPC_SEND` | `cap_slot, msg_ptr` | 256B 消息同步发送，成功 0；目标等待者可能被唤醒 |
| 4 | `SYS_IPC_RECV` | `cap_slot, msg_ptr` | 256B 同步接收，成功 0；无消息时阻塞 |
| 5 | `SYS_THREAD_EXIT` | `status` | 设置退出码并调度走，不返回 |
| 6 | `SYS_GET_TICKS` | 无 | 返回全局 tick（u64，由原子累加） |
| 7 | `SYS_CAP_REVOKE` | `slot` | 清空当前线程槽，成功 0 |
| 8 | `SYS_GET_CPU` | 无 | 返回 `MPIDR_EL1 & 0xff` |
| 10 | `SYS_CAP_COPY` | `dst_slot, src_slot, rights` | 同 CSpace 复制权限子集，成功 0 |
| 11 | `SYS_ENDPOINT_CREATE` | 无 | 创建 endpoint，返回当前线程空闲槽索引（0..15） |
| 12 | `SYS_CAP_GRANT` | `target_tid, src_slot, dst_slot, rights` | 仅父线程→SUSPENDED 子线程；权限子集，成功 0 |
| 13 | `SYS_THREAD_SPAWN` | `entry, arg` | 克隆 aspace 并创建 SUSPENDED 子线程，返回 tid |
| 14 | `SYS_THREAD_START` | `tid` | 父线程启动子线程，成功 0 |
| 15 | `SYS_THREAD_WAIT` | `tid, status_ptr` | 等待并回收子线程；退出码写入 `*status_ptr`，成功返回 0 |
| 16 | `SYS_CONSOLE_WRITE` | `cap_slot, buf, len` | 需 `KOBJ_CONSOLE`+`CAP_RIGHT_CONSOLE`；len≤256，成功 0 |

注：号 1 和 9 是早期调试调用保留空洞，当前不处理（返回 `KERR_NOSYS`）。`SYS_CAP_GRANT` 的内核路径只读 `x0..x3`；用户封装若多传一个 0 在 `x4` 会被忽略。

### 4.1 关键实现细节

- `resolve_endpoint(thread,slot,required_rights)`：检查 `slot<16`、对象非空、`type==KOBJ_ENDPOINT`、`(rights & required)==required`，否则 `NULL -> KERR_PERM`。同一线程的 CSpace 只被自己修改（或父线程在它 SUSPENDED 时），运行时不会与父并发写。
- `SYS_CAP_GRANT` 权限检查：`(rights & ~source->rights)!=0` 或 rights>32-bit 返回 `KERR_PERM`；目标槽原有对象会被 `put`，新对象先 `get`。
- `SYS_THREAD_WAIT` 使用局部 `u64 exit_code`，成功回收子线程后将值 `copy_to_user` 到 `status_ptr`；若该复制失败，子线程已被销毁，错误返回 `KERR_EFAULT`（当前用户传的是栈地址，正常不会失败）。
- `SYS_CONSOLE_WRITE` 在拷贝前先做能力校验，因此无权限调用不会读取其缓冲区；len 上限 256 对应内核栈 `buffer[256]`，console 服务的日志上限 200 字节。
- `SYS_THREAD_EXIT` 返回路径被 `schedule_locked` 取代，不回到用户；若当前线程是父=NULL 则自动调度回收，若父存在则等待 WAIT。

## 5. 当前 API 的边界与后续扩展

- 能力类型目前只有 endpoint 与 console 可被用户持有；`KOBJ_THREAD` 尚未实例化为可传递 handle。父子校验替代 thread capability 是当前最短路径，后续可把 thread 对象加入 capability 模型，解除父子限制并支持非父子授权。
- `SYS_CAP_GRANT` 只允许对 SUSPENDED 子线程操作，是故意的事务边界：子线程启动后不再允许并发改其 CSpace，避免 use-after-free。
- `SYS_IPC_SEND/RECV` 无超时/取消；等待队列通过 `wait_node` 挂起线程，不能同时等待多个 endpoint。后续可扩展 notification、select、timeout。
- 当前消息是内核复制的 256B 内联缓冲，不是共享内存；对于更大数据可引入 memory object/共享页能力。
- 错误码只有小型负数，不含详细位置；调试时可结合内核日志和用户行号辅助定位。
