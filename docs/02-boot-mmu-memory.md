# 02. 启动、页表与内存管理

## 1. 链接布局与镜像

`arch/arm64/linker.ld` 把镜像分为两套地址：

| 区域 | 链接地址 | 加载/运行特点 |
| --- | --- | --- |
| `.boot.text/.boot.data/.boot.bss` | 物理低地址 `0x80000` 起 | CPU0 在 MMU 关闭时执行；`.boot.bss` 存放低地址引导栈与页表 |
| `.text/.rodata/.data/.bss/.stacks` | `KBASE + 物理偏移`，`KBASE=0xffff800000000000` | LMA 紧接低地址引导段之后；MMU 打开后由高半区执行 |

程序头分成四个 `PT_LOAD`：`boot_text`(RX)、`boot_data`(RW)、「内核 text」(RX)、「内核 data」(RW)。这样链接器不会生成 RWX 段，也便于 QEMU 按物理 LMA 装载。

关键边界符号：

- `__boot_start/__boot_end`：低地址引导范围；
- `__bss_start/__bss_end`：高半区 `.bss`，由 `kernel_entry_high` 清零；
- `__image_start/__image_end`：高半区内核镜像起止；`mm_init()` 用 `virt_to_phys(__image_end)` 得到物理末地址，在其后放置 `struct page` 元数据。

`objcopy -O binary` 生成的 `kernel8.img` 只包含 PROGBITS 段（`.bss/.stacks` 为 NOBITS，由 QEMU 的 RAM 初始为零），`kernel8.elf` 保留 VMA/LMA/符号供调试。实测 ELF 启动时 QEMU 直接四核进入 `_start`，raw 镜像启动时 `x0=0x100`（固件提供 DTB 指针）且需要 CPU0 写 spin-table 唤醒其余核。

## 2. 低地址引导流程

入口 `_start` 位于 `arch/arm64/boot/start.S`：

1. `msr daifset,#0xf` 屏蔽全部异常，把 loader 参数保存到 `x20`。
2. 读取 `mpidr_el1 & 0xff` 作为 CPU 编号，`>= PLAT_CPU_NUM(4)` 的核直接 WFI 停机。
3. `switch_to_el1` 根据 `CurrentEL` 从 EL3 或 EL2 降到 EL1h，并设置 `HCR_EL2.RW=1`、`CNTHCTL_EL2` 允许 EL1 访问物理计数器、`CPTR_EL2=0x33ff`、`CPACR_EL1.FPEN=0b11`。EL3 路径还会写 `SCR_EL3.NS=1/RW=1/HCE=1`。
4. 降级后重新设置 SP_EL1——EL1 的 SP 是独立 bank，必须在 `eret` 之后才能装低地址引导栈。这是早期版本第一个数据中止的根因。
5. CPU0 调用 `boot_mmu_build_tables()`、`boot_mmu_enable_primary()`；随后在 `.boot.data` 的 `boot_go_secondaries` 写 1 并 `sev`。从核在此之前 WFE 等待，看到标志后调用 `boot_mmu_enable_secondary()`，复用 CPU0 建好的页表并打开自己的 MMU。
6. 所有核通过 `ldr x0,=kernel_entry_high; br x0` 跳到高半区；`x19`(CPU 号) 与 `x20`(boot_arg) 被保留。

### 2.1 为什么需要低地址/高地址两套地址

MMU 关闭时 PC 是物理 `0x80000`，此时无法访问 `0xffff800000080000` 的高地址内核。打开 MMU 时 TTBR0 临时提供低地址恒等映射，TTBR1 提供高半区映射，因此 bootstrap 可以在低地址继续执行并完成跳转。进入 C 内核后，调度器切用户地址空间时会替换 TTBR0；内核后续只依赖 TTBR1，低地址内核映射不会带到用户任务中。

### 2.2 两段式引导页表

`arch/arm64/boot/boot_mmu.c` 使用 4 KiB 页表粒度和 2 MiB 块映射（L2 块描述符）：

- `ttbr0_l0[0] -> ttbr0_l1`；`ttbr0_l1[0] -> ttbr0_l2` 覆盖物理 `[0,1 GiB)` 恒等映射；`ttbr0_l1[1] -> ttbr0_local_l2` 只映射 `0x40000000` 起 2 MiB 的本地外设。
- `ttbr1_l0[256] -> ttbr1_l1`（因为 48-bit 高半区起始索引为 256）；`ttbr1_l1[0] -> ttbr1_l2` 覆盖 `[KBASE,KBASE+1GiB)`；`ttbr1_l1[1] -> ttbr1_local_l2` 映射 `KBASE+0x40000000`。
- `[0,0x3f000000)` 使用 Normal WBWA、Inner Shareable、AF=1；高半区物理前 2 MiB 块可执行（内核镜像在 `0x80000` 起），其余直映射为 PXN+UXN。`0x3f000000..0x40000000`（PL011/GPIO 等）和 `0x40000000..0x40200000`（ARM local timer/mailbox）都映射为 Device-nGnRE + PXN+UXN。

寄存器配置：

- `MAIR_EL1`：Attr0=`0xff` Normal WBWA，Attr1=`0x04` Device-nGnRE，Attr2=`0x44` Normal Non-cacheable。
- `TCR_EL1`：T0SZ=16、T1SZ=16（48-bit VA），IRGN/ORGN=WBWA，SH=Inner Shareable，TG0/TG1=4 KiB，IPS 从 `ID_AA64MMFR0_EL1.PARange` 读取并截到 48-bit。
- `SCTLR_EL1`：清 A/SA/SA0/WXN/EE/E0E，置 M/C/I；写后 `dsb sy; isb; ic ialluis; tlbi vmalle1`。

### 2.3 高半区入口与从核同步

`arch/arm64/boot/entry.S::kernel_entry_high`：

- 把 SP 设为高地址 `cpu_stacks + (cpu+1)*0x4000`；
- 安装 `exception_vectors`，把 `TPIDR_EL1` 清 0（运行用户线程后才指向当前 TCB）；
- CPU0 清零 `__bss_start..__bss_end` 并调用 `boot_main(x20)`；
- 从核在 `secondary_go` 上 WFE，被 CPU0 `smp_release_secondaries()` 唤醒后调用 `secondary_start(cpu)`。

CPU0 的 `smp_release_secondaries()` 同时负责 raw 镜像的固件 spin-table：向 0xe0/0xe8/0xf0 写入低地址入口 `0x80000`，从高半区直映射写物理地址并用 `dc cvac` 清理到 PoC，再置 `secondary_go=1` 并 `sev`。

## 3. 运行期用户页表

用户页表只通过 TTBR0 生效，由 `struct aspace { paddr_t ttbr0; vaddr_t entry; }` 表示。映射属性在 `kernel/aspace.c`：

| 映射 | PTE 属性 | EL0 | EL1 |
| --- | --- | --- | --- |
| ELF `PF_X` 段 | AP=11（EL0 RO）、PXN=1、UXN=0、AF、SH inner、nG | 可读、可执行 | 只读、不可执行 |
| ELF `PF_W` 段 / 用户栈 | AP=01（EL0 RW）、PXN=1、UXN=1 | 可读写、不可执行 | 可读写、不可执行 |
| 只读非执行段 | AP=11、PXN=1、UXN=1 | 可读、不可执行 | 只读、不可执行 |

`aspace_switch()` 在调度器选择下一个线程时写 `TTBR0_EL1` 并执行 `tlbi vmalle1; dsb ish; isb`。内核代码和数据都在 TTBR1，切换 TTBR0 不会影响内核取指和数据访问。

**重要教训**：MMIO 地址在进入用户态后不能再用低地址 `0x3f201018` 访问，因为低地址恒等映射随 TTBR0 切换到了用户页表。PL011、本地定时器和 Mailbox 都必须用 `KBASE + 物理地址`（`phys_to_virt()`）访问。早期 M2 验证中 `uart_putc` 访问低地址导致 EL1 Data Abort，修复后才有完整用户输出。

## 4. ELF64 加载器

`aspace_create_from_elf()`（[kernel/aspace.c](../kernel/aspace.c)）读取嵌入内核 rodata 的 `user_init.elf`：

1. 校验 `e_ident` 为 ELF64 little-endian、`e_type=EXEC`、`e_machine=183(AArch64)`、`e_phentsize=56`、程序头表在文件范围内。
2. 对每个 `PT_LOAD` 且 `p_memsz>0` 的段：
   - 拒绝同时有 `PF_W` 和 `PF_X` 的段；
   - 检查 `p_filesz<=p_memsz`、文件偏移范围、虚拟地址无溢出、`(p_vaddr & 0xfff) == (p_offset & 0xfff)`；
   - 按页分配清零物理页，把 `[p_vaddr, p_vaddr+p_filesz)` 与当前页的交集从文件复制到对应页内偏移，BSS 部分保持零；
   - 检查同一虚拟页未被之前的段占用，然后用对应权限调用 `map_user_page`。
3. 在 `USER_STACK_BASE=0x70000000` 映射一页 RW+NX 零栈。
4. 确认 `e_entry` 落在已映射用户页，保存到 `as->entry`。

当前 `user_init.elf` 的段布局（链接脚本 `user/linker.ld`；基址 `0x20000000`）：

- `PT_LOAD` RX：`.text`（含入口 `.text.entry`）+ `.rodata`
- `PT_LOAD` RW：`.data` + `.bss`（`block_disk`、`fs_inodes`、`fs_next_sector` 等）

## 5. 地址空间克隆与销毁

### 5.1 克隆 `aspace_clone_user`

`SYS_THREAD_SPAWN` 为子线程创建独立进程式地址空间，而不是共享父页表：

- 递归遍历 L0->L1->L2->L3；每遇到有效表描述符就分配新表页，保留除物理地址外的属性位；
- 每个 L3 页描述符分配新物理页，`memcpy` 原页内容，把新物理地址与原属性组合成新 PTE；
- 当 VA 等于 `USER_STACK_BASE` 时清零新栈页，避免子线程继承父栈数据；
- 根页与 `entry` 写入新 `struct aspace`。

因此 `fs`、`block`、`console`、client、busy worker 各自拥有独立 `.data/.bss/栈`，全局变量彼此隔离；服务间只能通过 IPC 通信。

### 5.2 销毁 `aspace_destroy`

仅在目标线程已不在任何 CPU 上执行时调用（`thread_destroy_locked`）：

- `free_table_level(root,0)` 递归三级遍历：level<3 的表描述符继续递归；L3 叶子页 `free_pages(phys_to_virt(pa),0)`；每级表页也释放；最后释放根页；
- `kfree(as)` 归还 `struct aspace`。

当前所有用户映射都是 4 KiB 页，不允许块映射出现在用户页表中；遇到非法块描述符直接 `BUG`。

## 6. 用户内存复制

`copy_from_user(as, dst, user_src, len)` / `copy_to_user(as, user_dst, src, len)` 在 `kernel/aspace.c`：

- 先检查范围：来源允许 `[USER_IMAGE_BASE=0x20000000, USER_STACK_TOP=0x70001000)`；目的只允许 `[USER_STACK_BASE=0x70000000, USER_STACK_TOP)`；同时检查 `len` 不越过上限。
- 循环按页调用 `aspace_translate()` 查当前用户页表得到物理页；失败返回 `KERR_EFAULT`。
- 用 `phys_to_virt(pa)` 得到高半区直映射指针，在内核缓冲和用户页之间 `memcpy` 块；每次最多复制到页边界。

关键边界：`copy_from_user` 可读取 RX 代码/rodata 页（用户日志字符串、IPC 请求常量等），`copy_to_user` 绝不能写代码/只读数据页；早期实现中两个下限写反，导致用户 rodata 日志无输出并存在向只读页写入的隐患。

## 7. 物理内存管理：伙伴系统

`kernel/mm/mm.c`、`buddy.c`、`slab.c` 构成内核对象分配底座。

### 7.1 物理范围与元数据

- 平台可用 RAM 上界 `RASPI3_USABLE_RAM_END = 0x3d000000`（1 GiB RAM 减去 32 MiB GPU 保留）。
- `free_start = ALIGN_UP(virt_to_phys(__image_end), 4 KiB)`；其后放置 `struct page` 数组；
- 估计上限 `max_pages = available/(PAGE_SIZE+sizeof(struct page))`，元数据大小 `ceil(max_pages*32 / 4K)*4K`；
- 将元数据结束地址向上对齐到 `BUDDY_MAX_BLOCK_SIZE = 8 MiB` 作为 pool 起始；剩余物理空间按 4 KiB 分页。当前镜像约 `0xc3000` 结束，元数据约 `7744 KiB`，pool 从 `0x1000000` 开始，可用约 245760 页（960 MiB）。
- `struct page { list_head list; void *slab; uint order; uint flags; }`；只有块首页在 `free_lists[order]` 中；`FREE` 标志与 `order` 描述块状态。

### 7.2 初始化、分配、释放

`BUDDY_MAX_ORDER=12` 表示可用阶 `0..11`，最大块 `2^(11+12)=8 MiB`。pool 起始对齐 8 MiB，保证 `pfn % 2^order == 0` 的伙伴对齐不变量。

- `buddy_init()`：按 order 从 11 递减到 0，贪心切出 `pfn` 对齐且不越界的最大块加入链表。
- `buddy_alloc_pages(pool, order)`：在 `spin_lock_irqsave(&pool->lock)` 下向上找第一个非空链表；弹出块并逐阶分裂，右半块加入低阶空闲链表，最终设置首页 `order`、清 `FREE`、清 `slab`、`free_pages -= 2^order`，返回 `struct page *`。
- `buddy_free_pages(pool, page)`：检查页范围、order、未重复释放、`slab==NULL`、pfn 对齐；尝试与 `pfn ^ (1<<order)` 的伙伴合并，要求伙伴 `FREE` 且同 order，合并时更新；最终把合并后的头页加入对应 free list。合并逻辑修复了旧实现把“已合并 buddy 的页”当成空闲块以及统计重复计数的问题。
- `page_to_virt/paddr` 与 `page_from_virt/paddr` 负责物理页与高半区直映射地址互转；`alloc_pages(order)` 返回第首页直映射地址，`free_pages(addr,order)` 是其反向接口。

### 7.3 slab 分配器

`kernel/mm/slab.c` 面向内核小对象（`struct thread`、`struct aspace`、`struct endpoint`、`struct console_object` 等）：

- 7 个尺寸类：16/32/64/128/256/512/1024 字节；每类一个 `kmem_cache`，有 partial/full 两个 slab 链表和自旋锁。
- `slab_create()` 向伙伴系统申请一页，页首放 `struct slab` 头（`freelist`、`total`、`inuse`、`class_index`），从对齐后的对象区建立单链表空闲表；`page->slab` 回指该 slab。
- `slab_alloc()`：优先从 partial 取对象；partial 为空则创建新 slab；取空时把 slab 移到 full。
- `kmalloc(size)`：`<=1024` 走 slab；`>1024` 按 `order = ceil(log2(size))` 向伙伴系统申请连续页，`page->slab=NULL`，直接返回页直映射地址。
- `kfree(ptr)`：要求 `ptr` 在高半区直映射范围；取出 `page_from_virt()`：若 `page->slab` 非空则归还对象到所属 cache；为空则按页 order 释放给伙伴系统。此路径是 `thread->kstack`（order=1）和用户页表/用户页（order=0）回收的基础。
- slab 页目前不会在 cache 变空时归还伙伴系统，属于后续可扩展点。

## 8. 启动自检

`kernel/init_tests.c::kernel_self_test()` 在创建用户任务前运行：

1. **页分配**：分配 order 0 与 order 3 页，检查对齐、写模式并读回，然后 `free_pages()`；核对 buddy `free_pages` 恢复到分配前数量（自检前 idle TCB slab 已占用一页，所以当前日志显示 free=245758）。
2. **slab**：10 种大小（16/24/100/255/512/777/1024/2048/4096/5000）各分配两块，检查非空、地址不同、16 字节对齐，写入不同字节模式并逐字节核对，再逆序释放；包括 slab 与大块 Buddy 路径。
3. **定时器 IRQ**：`arch_irq_enable()` 后忙等计数到 10 个 tick（2 秒 deadline），确认 `unhandled_irqs==0`；这一步同时验证 GIC/本地定时器路由在四核下工作。

自检结果输出 `KERNEL_SELF_TEST: PASS` 后才会进入 EL0 init，失败仅记录错误并继续诊断模式。
