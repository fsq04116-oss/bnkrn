# BNKRN_driver v3 升级说明

> 基线：`Aniansoda/BNKRN_drivers` main（2026-11-29）
> 目标：把 `DRIVER_PROMPT.md` 第六节“实测短板”与第八节“升级路线”里的能力真正落到内核侧
> 兼容：旧 opcode（0x01..0x5B）语义与结构体**一字未改**，旧客户端不用改代码

---

## 零、事故复盘：一次「4 字节写 0」把系统 libc 写坏了（6.1 的现场实证）

> 时间：2026-11-30 15:30 左右，设备 `23117RK66C`（6.1.138-android14），
> 连 USB 准备上机验证本版改动时发现。

**现象**：`adb shell` 任何命令都返回

```
CANNOT LINK EXECUTABLE "/system/bin/sh":
  "/apex/com.android.runtime/lib64/bionic/libc.so" has bad ELF magic: 00000000
```

即设备**无法再启动任何新进程**（adbd 已在跑的进程不受影响，所以 adb 还连着）。

**取证**（全部通过 adb 的 sync 服务读文件，不需要 shell）：

| 检查 | 结果 |
|---|---|
| `libc.so` 大小 | 1244320 字节（正常） |
| 前 32 字节 | `00 00 00 00 \| 02 01 01 00 \| … \| 03 00 b7 00 \| 01 00 00 00` |
| 解读 | `EI_CLASS=2`(64 位)、`EI_DATA=1`(LE)、`e_type=3`(ET_DYN)、`e_machine=0xb7`(AArch64) 全部正常，**只有 e_ident[0..3] 本该是 `7f 45 4c 46` 的 4 字节变成 0** |
| 同一 APEX 的 `libm.so` / `libdl.so` | magic 都是 `7f 45 4c 46`，完好 |
| `/apex/com.android.runtime` 挂载 | `/dev/block/loop17  erofs  ro`（只读、按需解压） |

**结论**：镜像本身没坏（erofs 只读，写不进去），坏的是 page cache 里那一页 —— 一次
**4 字节、写值 0、文件偏移 0** 的写打进了 libc.so 的文件映射页。只读文件系统的脏页
无法回写，所以磁盘镜像仍是干净的，重启丢弃缓存即恢复。

**恢复**：长按电源键 10 秒强制重启（`adb reboot` 会回退到 `sh -c reboot`，同样被坏
libc 挡住，实测 uptime 未归零；`adb root` 更不能用 —— adbd 重启要靠 libc，起不来就
彻底失联）。

**与本版改动的关系**：这条路径正是 `DRIVER_PROMPT` 6.1 描述的静默写坏 —— 物理地址
直写绕过了 COW，写的是文件页而不是进程私有副本。本版默认 `write_guard=1` 后：

```
文件映射 / 代码段 / 只读数据 的 VMA 没有 VM_WRITE
-> OP_WRITE_MEM 直接返回 -EACCES
-> 不会再落到 page cache 上
```

也就是说**这版改动正好把这次事故堵死**。要在文件映射页上做手脚（比如改代码段），
走 `OP_PAGE_HOOK`（同 VA 双物理页）或 `OP_BP_COND`（命中即改寄存器），不要用裸写。

---

## 一、这次加了什么（逐条对账）

### 1.1 DRIVER_PROMPT 第六节 · 实测短板

| 编号 | 原问题 | 这次的处理 | 位置 |
|---|---|---|---|
| 6.1 | 写操作无地址合法性校验，写错地址静默成功 → 目标崩溃 | 写前 `find_vma` + `VM_WRITE` + 边界校验，按原因返回 `-EFAULT` / `-EACCES` / `-EINVAL`；可选写后读回校验返回 `-EIO`；批量写有逐项 errno | `memory.c: bnkrn_check_writable() / __write_mm() / __write_chunk()`，`entry.c: OP_WRITE_MEM / OP_WRITE_BATCH_EX` |
| 6.2 | `hide_driver=1` 后是黑盒，dmesg 看不到东西 | 诊断旁路：每类 op 成功/失败/累计耗时/最大耗时、缓存命中、缓存失效次数、告警环、trace 环，全部走 netlink；`verbose` 0/1/2 分级；`verbose=2` 还能落盘 | `bnkrn_diag.c`（新），`OP_DIAG` / `OP_DIAG_TRACE` / `OP_DIAG_DUMP` |
| 6.3 | 页映射缓存可能静默读错（munmap+mmap 同 VA 后 PA 指向已释放页） | VA→PA 缓存加 generation；`do_mmap` / `do_munmap` / `do_madvise` kprobe 发现被监视的 mm 变动就 `gen+1`，旧槽位下次查表直接 miss；TTL 保留作兜底 | `memory.c: bnkrn_tr_cache_invalidate()`，`mmuwatch.c`（新） |
| 6.4 | ACE 只覆盖文件视图，不覆盖内存视图 / 代码段校验 | 该缺口由既有 `OP_PAGE_HOOK`（0x57，同 VA 双物理页：读=原始页、取指=补丁页）覆盖，本次补文档与验证方法；另新增 `OP_BP_COND` 让“只在该改写时改写”成为可能，减少必须改内存的场景 | `pagehook.c`（既有）+ 本文 §2.6 |
| 6.5 | 隐藏是“过滤”不是“删除”，且上限写死、超限静默失败 | 上限可配（`max_hidden_files=` / `max_hidden_pids=` / `OP_HIDE_CFG`），超限返回 `-ENOSPC` 并计数进 `OP_DIAG`；同时挂 `filldir64` **和** `filldir`（覆盖 32 位 compat 枚举） | `hide.c`，`OP_HIDE_CFG` |
| 6.6 | `inte` 字段语义未文档化，调用方不知道该传 0 还是 1 | 语义写进 `comm.h` 注释；`OP_ACE_QUERY` 新增 `ACE_QUERY_INTE`（cmd=4）读回真实生效值（0/1/`ACE_INTE_UNSET`） | `ace.c: ace_get_ctrl()`，`ACE_QUERY_INTE` |

### 1.2 DRIVER_PROMPT 第八节 · 升级路线

| 优先级 | 项 | 状态 | 说明 |
|---|---|---|---|
| P0 | 写操作地址校验 + 明确错误码 | ✅ 完成 | 见 6.1 |
| P0 | 诊断旁路（OP_STATS verbose） | ✅ 完成 | 独立 `OP_DIAG`，`OP_STATS` 保持原样 |
| P1 | 页表缓存 invalidation | ✅ 完成（gen 计数方案 B） | 选 B 而不是 `mmu_notifier`：`mmu_notifier_ops` 回调签名在 6.12→6.14 变过，本模块要兼容 5.10~6.18，kprobe+指针比较没有版本耦合；挂不上自动退回 TTL |
| P1 | 内存差异快照（A→触发→B→差异） | ✅ 完成 | `OP_SNAP_*`，两种模式：地址表 / 页 hash |
| P2 | COW 页快照（对抗代码段校验） | ⚠️ 既有 `OP_PAGE_HOOK` 已实现“读原始 / 执行补丁”的分离 | 本次未重写 pagehook；理由与残余风险见 §5.1 |
| P2 | 断点带条件 / 带动作 | ✅ 完成 | `OP_BP_COND`，wrpbp 与 clonebp 都接了 |
| P2 | 指针链自动反向解析 | ✅ 完成 | `OP_PTRSCAN_*`，system_wq 异步扫描 |
| P3 | netlink 客户端认证（token 握手） | ✅ 完成 | `auth_token=` + `OP_AUTH` |
| P3 | 动态会话（unit 29 一个仲裁 + session_id 分发） | ⛔ 未做 | 需要把全局单例会话改成会话表，牵动 pagehook/clonebp/wrpbp 的全局状态，收益是“多个客户端并存”，当前单 daemon 模型用不到；见 §5.2 |
| P3 | BTF 全自动适配 | ⛔ 未做 | 现状是 `tools/btf_offsets.py` + `mm_pgd_off=` / `mm_task_size_off=` 手动覆盖；全自动要内置 BTF 解析器，属于独立工程 |

---

## 二、API 契约

所有新结构体都在 `kernel/comm.h` 末尾（v3 段落），用户态镜像在 `user/BNKRN-对接头文件.h`（带 `static_assert` 校验尺寸）。字段顺序、对齐、出参位置与内核侧完全一致。

### 2.1 写校验与 errno（0x04 / 0x6C）

```c
/* 旧: 失败一律 -EFAULT, 调用方分不清「没映射」和「不让写」 */
/* 新: */
0          成功
-EFAULT    目标地址未映射, 或请求跨越 VMA 边界
-EACCES    已映射, 但该 VMA 没有 VM_WRITE (代码段 / 只读数据)
-EINVAL    size == 0 / 地址溢出
-EIO       write_verify=1 时, 写后读回不一致
```

调用方判读示例：

```c
long r = bnkrn.write_mem_ex(addr, &hp, 4);
if (r == BNKRN_WRITE_EREADONLY)
        /* 写到了 .text 或只读段: 说明候选地址是错的, 不要重试 */
```

批量写（`OP_WRITE_BATCH_EX`）每项带回 `status`：

```c
BATCH_ITEM_EX items[2] = {
    { .addr = hp_addr, .size = 4, .buffer = &hp },
    { .addr = 0x10,    .size = 4, .buffer = &hp },   /* 故意错一个 */
};
bnkrn.write_batch_ex(items, 2);
/* items[0].status == 0, items[1].status == -EFAULT */
```

模块参数：

```
write_guard=1   (默认) 写前校验; 0 = 回退旧行为(不校验, 永远尝试写)
write_verify=0  (默认) 写后读回校验(≤64 字节); 1 = 开启, 不一致返回 -EIO
```

> 隐蔽性：`find_vma` 只读内核结构，不产生任何可被目标进程观测的副作用；读回校验多一次同页映射（不落到目标进程的页表之外）。

### 2.2 诊断旁路（0x68 / 0x69 / 0x6F）

```c
BNKRN_DIAG_REQUEST *r = calloc(1, sizeof(*r));   /* ~11.7 KiB, 别放栈上 */
r->cmd = 0;                                     /* 0=读统计 1=设 verbose */
xfer(OP_DIAG, (uintptr_t)r);
printf("write ok=%llu rej_ro=%llu tr_inval=%llu\n",
       r->diag.cnt[BNKRN_CNT_WRITE_OK],
       r->diag.cnt[BNKRN_CNT_WRITE_REJ_RO],
       r->diag.cnt[BNKRN_CNT_TR_INVAL]);
for (i = 0; i < r->diag.op_count; i++)
        printf("op 0x%08x ok=%llu err=%llu avg=%llu ns\n", ...);
```

* `op[]` 只回“有动静”的 op（不是 256 行全 0），`op_count` 给出有效条数
* `warns[]` 是 32 条告警环：`hidelim`（隐藏超限）、`hidekprobe`（探针挂不上）、`dump`（落盘失败）……
* `verbose`：`0`=只累计；`1`（默认）=另记失败进 trace 环；`2`=全量 trace + 允许 `OP_DIAG_DUMP`
* `OP_DIAG_TRACE` 按全局序号分页取环（512 条），返回 `seq` 作为下次 `cursor`
* `OP_DIAG_DUMP` 写纯文本到 `diag_path`（默认 `/data/local/tmp/bnkrn_trace`）；`kernel_write` 用 `bnkrn_kallsyms_lookup_name` 运行期解析，解析不到返回 `-EOPNOTSUPP`（不假装成功）

> 隐蔽性：全部输出走 netlink 回包，不写 dmesg、不建 `/proc` / `/sys` 节点；落盘是显式触发的用户请求，路径可控。

### 2.3 内存差异快照（0x60..0x64）

两种模式：

```c
/* 模式 A: 已经有一批候选地址, 想知道哪个跟着变 */
int32_t h;
uint64_t cand[3] = { 0x6b9b6c0038ULL, 0x6b432e3b68ULL, 0x6b432e3b90ULL };
bnkrn.snap_create_list(cand, 3, BNKRN_SNAP_VALUE_4, &h);
/* ... 让角色掉血 ... */
SNAP_DIFF_RECORD out[8];
uint32_t changed, truncated;
bnkrn.snap_diff(h, out, 8, &changed, &truncated);
/* out[0] = { addr, old, new } —— 只有真正变化的那几个 */
bnkrn.snap_destroy(h);
```

```c
/* 模式 B: 只知道大概在某段堆里, 按页找变化 */
bnkrn.snap_create_range(hp_region_start, hp_region_start + (16 << 20), &h);
/* ... 触发一次动作 ... */
bnkrn.snap_diff(h, out, 128, &changed, &truncated);   /* addr 是页基址 */
/* 命中页 → 在 4 KiB 内做值扫描, 搜索空间直接砍两个数量级 */
```

限制与行为：

| 项 | 值 | 说明 |
|---|---|---|
| 快照数 | 8 | 句柄 0..7，用完要 `OP_SNAP_DESTROY` |
| 地址表上限 | 1 Mi 项 | 8 MiB(地址) + 8 MiB(基线) + 1 MiB(valid) |
| 页 hash 上限 | 256 Ki 页（1 GiB） | 2 MiB + 256 KiB |
| 单次 diff 回填 | 8192 条 | 超了 `truncated=1`，`changed` 仍是真实总数 |
| 读失败条目 | `valid=0` | diff 时跳过并累计 `errors`，不会把“读不到”当成“变了” |

`OP_SNAP_TAKE` 用当前值重建基线（做增量 diff 用：每次 diff 完 take 一次，只关心相邻两次）。

> 隐蔽性：数据全在驱动自己的 vmalloc 里，目标进程侧零痕迹；扫描走既有物理读路径。

### 2.4 指针反查（0x65..0x67）

```c
bnkrn.ptrscan_start(target_addr, /*span*/ 0x1000, BNKRN_PTRSCAN_F_RANGE);
/* 立刻返回; 扫描在 system_wq 上跑 */
while (1) {
    PTRSCAN_STATUS st;
    uint64_t hits[256];
    uint32_t n;
    bnkrn.ptrscan_get(hits, 0, 256, &n, &st);
    if (st.state != BNKRN_PTRSCAN_RUNNING) break;
    usleep(200000);
}
/* hits[] = 存放着“指向 target 的指针”的槽地址 */
```

* `BNKRN_PTRSCAN_F_EXACT`：值 == target；`BNKRN_PTRSCAN_F_RANGE`：落在 `[target, target+span)`
* 只扫 8 字节对齐（ARM64 指针必对齐，少读一半）
* 默认跳过只读 VMA（指针槽一定在可写数据段），需要全扫加 `BNKRN_PTRSCAN_F_RDONLY_OK`
* `VM_IO|VM_PFNMAP` 一律跳过（设备映射，读了没意义）
* 单实例：正在跑时再 `START` 返回 `-EBUSY`
* 结果满 `max_results` 置 `truncated` 并提前结束（追到 4000 个候选已无意义，说明目标值太常见）

> 隐蔽性：**不新建内核线程**（`kthread` 会在 `ps -T` 里多一行特征名），走 `system_wq` 的 work，线程名仍是系统默认的 `kworker/*`。

### 2.5 断点条件 / 动作（0x6D）

```c
/* 例: wrpbp 第 0 个观察点, 只在 X2 == 0 时才把向量写回去 */
BNKRN_BP_COND_REQUEST c = {
    .target = BNKRN_COND_TARGET_WRPBP,
    .point_index = 0,
    .enable = 1,
    .hit_mod = 1,              /* 每 N 次命中才动作; 0/1 = 每次都动作 */
    .src = BNKRN_COND_SRC_REG,  /* REG / PC / SP / HITS / MEM */
    .reg = 2,
    .op  = BNKRN_COND_OP_EQ,    /* EQ NE LT GT LE GE MASK RANGE */
    .action = BNKRN_ACT_WRITE_MEM | BNKRN_ACT_SKIP,
    .val = 0,
};
bnkrn.bp_cond(&c);
```

动作位（`action`，0 视为全开）：

| 位 | 含义 | 适用 |
|---|---|---|
| `BNKRN_ACT_WRITE_MEM` | 写回 watch 地址的内存 | wrpbp |
| `BNKRN_ACT_REG` | 写回 X0..X28 | wrpbp / clonebp |
| `BNKRN_ACT_FREG` | 写回 S/D/Q | wrpbp / clonebp |
| `BNKRN_ACT_FPCR` | 改 FPCR | wrpbp / clonebp |
| `BNKRN_ACT_TPIDRRO` | 改 TPIDRRO_EL0 | wrpbp / clonebp |
| `BNKRN_ACT_SKIP` | 跳过触发的 store（卡写修复） | wrpbp |

* 条件不满足**只跳过动作**，命中记录照写（记录是只读的，不影响隐蔽性）
* `SRC_MEM` 用 `copy_from_user_nofault` 读（断点上下文唯一安全的读法），读不到视为条件不满足
* 清条件：`enable=0`，`point_index=0xFFFFFFFF` 清该 target 全部
* 重新装点（`OP_WRPBP_SET` / `OP_CLONEBP_REMOVE`）会清掉旧条件，不会串到新槽位

### 2.6 缓存失效（0x6E）

```c
bnkrn.cache_flush(BNKRN_FLUSH_TR | BNKRN_FLUSH_MAP);   /* 手动全清 */
```

自动失效的触发点（`mmu_watch=1`，默认开）：

```
do_munmap   arg0 == 被监视 mm        -> gen+1
do_madvise  arg0 == 被监视 mm        -> gen+1
do_mmap     current->mm == 被监视 mm -> gen+1
session_bind / exec 换 mm            -> gen+1
```

挂不上的机型（符号被裁 / 改名）会在 `dmesg` 打一行 `[bnkrn-mmu] ... 挂不上 ret=...`，
`OP_DIAG` 里 `tr_inval` 不会增长 —— 此时只剩 `tr_ttl_ms`（默认 2s）兜底。

### 2.7 netlink 鉴权（0x6A）

```bash
insmod bnkrn.ko auth_token=0xA5A5          # 0 = 不鉴权(默认)
```

```c
bnkrn.auth(0xA5A5);            /* 连接后第一条; 成功才允许其它 op */
/* 失败返回 -EACCES, 之后所有 op 都 -EACCES */
```

* 只作用于 netlink 通道；misc/ioctl 通道本来就是 `0600` root-only
* 握手状态按 **netlink portid** 记录（最多 8 个），进程重启 portid 变了要重新握手
* 目的：防同机其它 root 进程直接连 unit 就拿到任意进程读写能力

### 2.8 隐藏上限（0x6B）

```c
HIDE_CFG_REQUEST r = { .max_files = 48, .max_pids = 200 };  /* 0 = 不改 */
bnkrn.hide_cfg(&r);
/* r.cur_files/cur_pids 当前登记数, r.drops 超限被丢的请求数, r.hooks 挂上的 kprobe 数 */
```

* 编译期上限 64 / 256（数组大小），运行期只能往下调
* 超限：返回 `-ENOSPC` + `cnt[BNKRN_CNT_HIDE_DROP]++` + 告警环一条，不再静默失败
* 探针：`filldir64` 与 `filldir` 都挂（64 位进程 / 32 位 compat 进程两条路径）

### 2.9 ACE inte 语义（0x51 + cmd 4）

```
inte = 0            接管重建假节点: remove_proc_entry + proc_create 同名节点,
                    read 返回 0 长度, write 假装成功
inte = 1            只摘除: 只 remove_proc_entry, 不重建
inte = ACE_INTE_UNSET (0xFFFFFFFF)  从未设置过
```

```c
uint32_t inte, verbose;
bnkrn.ace_get_inte(&inte, &verbose);
```

---

## 三、文件清单

新增：

| 文件 | 作用 |
|---|---|
| `kernel/bnkrn_diag.c/.h` | 诊断旁路：op 统计、延迟、告警环、trace 环、落盘 |
| `kernel/mmuwatch.c/.h` | `do_mmap`/`do_munmap`/`do_madvise` kprobe → VA→PA 缓存 generation 失效 |
| `kernel/bnkrn_snap.c/.h` | 内存差异快照（地址表 / 页 hash） |
| `kernel/ptrscan.c/.h` | 指针反查（system_wq，不建线程） |
| `kernel/cond.c/.h` | 断点条件求值 + 动作掩码 |
| `kernel/hide.h` | 隐藏模块原型（原来靠 extern 隐式声明） |
| `tools/bnkrn_test_ext.c` | v3 专项测试客户端（纯 C，可直接交叉编译到设备） |

修改：

| 文件 | 改动 |
|---|---|
| `kernel/comm.h` | 新 opcode 0x60..0x6F + 新结构体 + 错误码 + 上限常量；`ACE_QUERY_REQUEST.reserved0/1` 更名为 `inte/verbose`（布局不变） |
| `kernel/entry.c` | 新 op 分发；`dispatch_cmd` + 计时包装；鉴权入口；新模块 init/exit |
| `kernel/memory.c/.h` | 写校验 + errno 化；写后读回校验；tr 缓存 gen；`bnkrn_vma_next`；`bnkrn_session_mm` |
| `kernel/nlcomm.c` | `OP_AUTH` 通过后按 portid 放行 |
| `kernel/hide.c` | 上限可配 + 溢出告警 + `filldir` 双钩 + `OP_HIDE_CFG` |
| `kernel/ace.c/.h` | inte 生效值记录 + `ACE_QUERY_INTE` |
| `kernel/wrpbp.c` | 条件/动作接入；每槽位命中计数 |
| `kernel/clonebp.c` | 条件/动作接入；拆点时清条件 |
| `kernel/bnkrn_cfg.c` | 改用 `hide.h` |
| `kernel/Makefile` | 新增 5 个目标文件 |
| `user/BNKRN-对接头文件.h` | v3 结构体 + `static_assert` + `c_bnkrn` 新方法 |
| `README.md` | 新 opcode 表、模块参数表、白名单范围修正 |

---

## 四、编译与验证

### 4.1 编译

```bash
# GitHub Actions: 仓库 Actions -> build-bnkrn-ko -> 选内核版本 -> 下载 artifact
# 本地交叉编译(以 6.12 为例):
make -C kernel-src ARCH=arm64 LLVM=-19 CROSS_COMPILE=aarch64-linux-gnu- M=$PWD/kernel modules
```

> **Windows 主机编不了**：kbuild 靠 bash/make/perl 与内核树里的脚本，本机没有 WSL、
> 没有 Linux、也没有 NDK（`E:\Android\Sdk`、`D:\Androidsdk` 下只有 platform-tools，
> 无 ndk 目录）。所以 ko 与 `bnkrn_test_ext` 都必须在 Linux/CI 上产出；设备侧只负责
> 加载与验证，用 `tools/device_test.ps1` 一键跑。

新增的 5 个 `.o` 已加进 `kernel/Makefile` 的 `bnkrn-y`，无需额外 Kconfig。

### 4.2 设备侧自检顺序

```bash
adb push bnkrn.ko /data/local/tmp/ && adb shell su -c 'insmod /data/local/tmp/bnkrn.ko'
adb shell 'dmesg | grep -iE "bnkrn|mmu"'      # 看 generation 探针挂上没

# 1) 诊断通道
adb push bnkrn_test_ext /data/local/tmp/ && adb shell su -c '/data/local/tmp/bnkrn_test_ext diag'
#    期望: tr_inval 随着目标进程 mmap/munmap 增长

# 2) 写校验
adb shell su -c '/data/local/tmp/bnkrn_test_ext writeprobe <pid> 0x10'
#    期望: ret=-14 EFAULT(地址未映射)
adb shell su -c '/data/local/tmp/bnkrn_test_ext writeprobe <pid> <libtersafe2.so .text 地址>'
#    期望: ret=-13 EACCES(已映射但 VMA 不可写)

# 3) 批量写逐项状态
adb shell su -c '/data/local/tmp/bnkrn_test_ext batch <pid> <可写地址> 4'
#    期望: item[0] OK, item[1] -14

# 4) 快照 diff
adb shell su -c '/data/local/tmp/bnkrn_test_ext snap <pid> <堆地址> 16777216 5'
#    期望: 5 秒里游戏跑动 → 只回少量变化的页

# 5) 指针反查
adb shell su -c '/data/local/tmp/bnkrn_test_ext ptrscan <pid> <血量结构地址> 4096'

# 6) 诊断落盘
adb shell su -c '/data/local/tmp/bnkrn_test_ext dump /data/local/tmp/bnkrn_trace'
adb pull /data/local/tmp/bnkrn_trace
```

### 4.3 回归（旧行为不能变）

```
OP_BIND / OP_READ_MEM / OP_MODULE_BASE / OP_ACE_SET / OP_ACE_QUERY   与旧版一致
OP_WRITE_MEM 成功路径行为一致（多了 VMA 校验，合法地址不受影响）
OP_WRITE_BATCH 返回值仍是「成功条数」
tools/bnkrn_test.c 的既有用例应全部通过（它没用到 v3 结构体）
```

---

## 五、明确没做的，以及为什么

### 5.1 COW 页快照（6.4 / P2）

现状：`pagehook.c` 的 `OP_PAGE_HOOK` 已经是“同 VA 双物理页”：

```
原始页  PTE_USER|RDONLY|UXN   用户读 → 看到干净字节 (ACE 代码段校验读这里)
影子页  无 PTE_USER, 可执行   CPU 取指 → 跑补丁后的指令
```

也就是说“ACE 读代码页拿原始快照、游戏执行拿修改页”**已经是既有能力**（`DRIVER_PROMPT` 8.2 描述的正是它）。这次没有重写 pagehook，原因是：把“按调用者 tgid 决定视图”做进去需要在 `do_mem_abort` 的 kprobe 里取 `current->tgid` 再选页，而 pagehook 的切页路径已经在 TLB shootdown 与 bailout 上做过时序对抗（`OP_CLONEBP_TIMING` 同族），改动它会把“已验证稳定”的路径重新变成未验证路径。

残余风险：如果 ACE 用**同一进程内的线程**去读代码页（读和算在同一 tgid），这套“读/执行分离”就不成立 —— 这种情况需要真正的 COW（按页写时复制 + 读侧快照），属于新工程。

### 5.2 动态会话（P3）

当前是全局单例 `g_sess`，`pagehook` / `clonebp` / `wrpbp` 的 `g_cb_mm` / `g_wrpbp_tgid` 等也是单例。改成 `session_id` 分发要同时把这三处的全局状态改成每会话上下文，且 `clonebp` 的页表操作与 `mm` 强绑定，收益（多个客户端同时挂不同游戏）目前用不到。留作下一版。

### 5.3 BTF 全自动适配（P3）

现状仍是 `tools/btf_offsets.py` 离线量 + `insmod mm_pgd_off= mm_task_size_off=` 覆盖。内置 BTF 解析器会在模块里带一份 ELF 解析代码（约 800 行），且与“体积/特征面最小”冲突。

### 5.4 其他已知边界

1. **`OP_PTRSCAN` 结果可能是巧合**：值是数据不是指令，一个恰好等于目标值的整数也会命中。追链时按“槽地址是否在已知结构体偏移上”二次过滤。
2. **`OP_SNAP` 的页 hash 只到页粒度**：页内变化只回页地址，页内定位要再扫。
3. **条件和命中计数不是严格原子的**：`wrpbp_hits[i]++` 在跨核迁移时可能差一两次，用于 `hit_mod` 节流足够，不要用于精确计数。
4. **`write_verify` 只对 ≤64 字节的段生效**：更大的块要么多一次映射，要么放弃校验，默认关闭。
5. **`mmu_watch` 的 kprobe 是系统级开销**：每次 `mmap`/`munmap` 多两次指针比较，量级是纳秒；如果在意可以 `mmu_watch=0`，退回纯 TTL。

---

## 六、回退开关一览

| 开关 | 默认 | 回退到 |
|---|---|---|
| `write_guard=0` | 1 | 旧行为：写前不校验，失败一律 `-EFAULT` |
| `write_verify=0` | 0 | 不做写后读回 |
| `mmu_watch=0` | 1 | 只用 TTL 失效 |
| `tr_cache=0` | 1 | 每次重新遍历页表（最慢但最准） |
| `tr_ttl_ms` | 2000 | 调整 TTL 兜底窗口 |
| `auth_token=0` | 0 | 不鉴权（旧行为） |
| `diag_verbose=0` | 1 | 只累计计数，不记 trace |
| `max_hidden_files / max_hidden_pids` | 16 / 64 | 旧上限 |

整套 v3 关闭时（`write_guard=0 mmu_watch=0 auth_token=0 diag_verbose=0`），驱动对旧客户端的可观测行为与 v2 完全一致。

---

## 七、改名 BNKRN 与打包（v1）

### 7.1 源码侧改名

| 位置 | 旧 | 现 |
|---|---|---|
| `kernel/Makefile` | `obj-m += bnkrn.o` / `bnkrn-y` | `obj-m += bnkrn.o` / `bnkrn-y` |
| 编译产物 | `bnkrn.ko` | `bnkrn.ko` |
| dmesg 前缀 | `bnkrn:` / `[bnkrn-cfg]` / `[bnkrn-hide]` / `[bnkrn-mmu]` / `[bnkrn-ace]` | `bnkrn:` / `[bnkrn-*]` |
| `MODULE_DESCRIPTION` | BNKRN Linux driver | BNKRN Linux driver |
| 默认 `ko_path`（hide 用） | `/data/local/tmp/bnkrn.ko` | `/data/local/tmp/bnkrn.ko` |
| misc 节点 | `bnkrnc` | `bnkrnc` |
| 共享页工作线程名 | `bnkrn-smmap` | `bnkrn-smmap` |

C 内部符号（`bnkrn_read_process_va` 等）没有改：它们是 static 或不出现在
`/proc/kallsyms` 的具名入口里，改名收益为零、风险是一大片重编。要在 kallsyms 层面
彻底不露名字，得走「strip 掉 `.symtab` + 只留必需导出」的路线，属于另一件事。

ACE 的名字黑名单同时保留 `bnkrn.ko` 与 `bnkrn.ko`：换名后旧文件残留在
`/data/local/tmp` 时同样不能被 ACE 看见。

### 7.2 加载横幅

同一个 `bnnb` 方块字，两处一致：

- 刷入器 console（`tools/flasher/jni/main.c: banner()`），下面紧跟
  `[BNKRN-channel] 驱动更新频道@bnstr`
- 内核 dmesg（`kernel/entry.c: bnkrn_banner()`），`insmod` 时打

### 7.3 已编译 ko 的模块名补丁

`struct module.name` 是 ko 里 `.gnu.linkonce.this_module` 段内 `char name[56]`，
名字只是数组里的字符串（实测偏移 = 段内 +24：`state(4)+pad(4)+list(16)`）。
`tools/rebrand_ko.py` 在段内找唯一的 `bnkrn\0` 改写成 `bnkrn\0`：

```
[OK] bnkrn-6.1.155.ko -> bnkrn-6.1.155.ko  name@sec+24
```

不动数据布局、不动重定位、不动 `__versions`，所以 CRC / vermagic 补丁流程完全不受影响。

### 7.3.1 版本号也一起改成 v1

`.modinfo` 是一串 NUL 分隔的字符串，条目顺序本身没有语义。所以版本号不需要重编：

```
原: ... parm=... description=... license=GPL author=... version=2026.11 license=GPL parm=...
新: ... parm=... description=... license=GPL author=... parm=... version=v1 \0\0\0\0\0
```

做法是把除 `version=` 之外的条目按原顺序重写一遍，最后写 `version=v1`，段尾剩余字节补 0
（内核扫描到空串就停，正好停在有效条目之后）。**段偏移与段大小都不变**，后面 17 个
`parm=` 一个不丢 —— 实测设备上：

```
/sys/module/bnkrn/version          ->  v1
/sys/module/bnkrn/parameters/...    ->  17 个参数全在 (hide_driver / gyro / nl_unit ...)
```

源码侧同步 `MODULE_VERSION("v1")`，CI 重编后结果一致；`tools/rebrand_ko.py --version v1`
是幂等的，已经是 `v1` 就跳过。
设备实测：

```
/proc/modules : bnkrn 405504 0 - Live 0x0000000000000000 (O)
/sys/module/bnkrn 存在; /sys/module/bnkrn 不存在; rmmod bnkrn 干净卸载
```

CI 重编出真 `bnkrn` 之后脚本自动跳过（幂等）。

> 残留：dmesg 里那几行 `bnkrn:` 来自 ko 的 `.rodata` 字符串，等长改写不了
> （`bnkrn:` 5 字节、`bnkrn:` 7 字节）。重编后自动消失。

### 7.4 包格式

```
BNKRN-driver驱动与对接文档 v1.zip
├── BNKRN-driver 驱动介绍.json
├── 驱动加载器/
│     └── BNKRN-drivers-load.sh      # aarch64 PIE, 22,462,144 字节
└── 驱动对接文档/
      └── BNKRN-对接头文件.h          # v3 协议 + c_bnkrn 别名
```

zip 带显式目录项（与官方 Ver.30.0 包 5 条 entry 同构）。一键重建：

```powershell
.\tools\pack_release.ps1 -ReferenceLoader 'E:\path\BNKRN-drivers-load.sh'
```

### 7.5 设备侧实测（23117RK66C / 6.1.138-android14）

```
██╗                                  ██╗
██║                                  ██║
██████╗    ███╗   ██╗   ███╗   ██╗   ██████╗
██╔══██╗   ████╗  ██║   ████╗  ██║   ██╔══██╗
██║  ██║   ██╔██╗ ██║   ██╔██╗ ██║   ██║  ██║
██████╔╝   ██║╚██╗██║   ██║╚██╗██║   ██████╔╝
╚═════╝    ╚═╝ ╚═╝╚═╝   ╚═╝ ╚═╝╚═╝   ╚═════╝
[+] [BNKRN-channel] 驱动更新频道@bnstr

[+] 载荷 6.1.155 → /data/local/tmp/bnkrn.ko (3684528 字节)
[+] insmod 成功
[+] 模块在线
```

内置载荷是从官方 Ver.30.0 包原样解出并改名的 6 个 ko（5.10 / 5.15 / 6.1 / 6.6 /
6.12 / 6.18），不含本版 v3 的新代码；要让 v3 进包，等 CI 编出 `bnkrn-*.ko`
后重跑 `tools/pack_release.ps1 -Ko ...`，流程不用改。
### 7.6 客户端链路验证（当前 v2 载荷）

```
# aarch64-linux-android21-clang -O2 -o bnkrn_test_ext tools/bnkrn_test_ext.c
# su -c /data/local/tmp/bnkrn_test_ext diag
[-] OP_DIAG = -25
```

`-25 = ENOTTY`：netlink 帧到达内核、内核回了包，只是当前载荷还是 Ver.30.0 的 v2
二进制，不认识 `0x68`。这条比「超时」有价值 —— 超时是通道没通，ENOTTY 是**通道通、
opcode 未实现**，正好把「客户端/协议栈没问题」和「ko 没重编」两件事分开。

换成 CI 编出来的 v3 ko 之后，同一条命令会打出版 `ops_total / 每 op 耗时 / 缓存命中 /
告警环`，不用改客户端。
---

## 八、本机交叉编译实录（WSL2 + LLVM 19，2026-11-30）

这一节记录「怎么在一台 Windows 机器上，用设备自己的 config 编出能装进手机的
`bnkrn.ko`」，以及中间踩的两个坑。脚本：`tools/build_wsl.sh`。

### 8.1 环境

| 件 | 取值 |
|---|---|
| Linux | WSL2 + `ubuntu-base-22.04.5` 手工 `wsl --import`（特性已启用时不需要重启） |
| 编译器 | `clang-19 / lld-19 / llvm-19`（apt.llvm.org jammy 源） |
| 内核源码 | `android.googlesource.com/kernel/common` 的 `android14-6.1` `+archive` 打包（228 MB，解压 1.5 GB，6.1.182） |
| 内核配置 | `adb pull /proc/config.gz`（44 KB，就是这台 6.1.138 的精确 config） |
| 目录 | 源码/构建全部在 WSL 文件系统内（`/root/kb/src`），不要放 `/mnt/e` |

### 8.2 关键步骤

```bash
scripts/config --enable  KPROBES KRETPROBES PERF_EVENTS HW_BREAKPOINT MISC_DEVICES
scripts/config --enable  DEBUG_INFO_BTF DEBUG_INFO_BTF_MODULES      # 见 8.3
scripts/config --disable AUTOFDO_CLANG WERROR TRIM_UNUSED_KSYMS
scripts/config --disable MODULE_SIG_ALL MODULE_SIG_FORCE CFI_PERMISSIVE
scripts/config --set-str CONFIG_LOCALVERSION "-android14-11-g0c3d559bcd85-ab14529422"
scripts/config --disable CONFIG_LOCALVERSION_AUTO

make LLVM=-19 ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- olddefconfig
make LLVM=-19 ... modules_prepare
make LLVM=-19 ... modpost && cp vmlinux.symvers Module.symvers   # 15702 行
make LLVM=-19 ... M=drivers/bnkrn modules                          # -> bnkrn.ko

python3 tools/zero_versions.py bnkrn.ko -o bnkrn-z.ko   # __versions 7552 -> 0
llvm-strip-19 --strip-debug bnkrn-z.ko                  # 4.1 MB -> 316 KB
```

### 8.3 坑一：`struct module` 尺寸（会直接 panic 重启）

第一次编出来的 ko 一 `insmod` 就把手机干重启。对比厂商那份 ko：

```
厂商 6.1.155: .gnu.linkonce.this_module = 0x440 (1088)
我们第一次  : .gnu.linkonce.this_module = 0x400 (1024)   ← 小 64 字节
```

`struct module` 里有一组 `#ifdef CONFIG_DEBUG_INFO_BTF_MODULES` 的字段（`btf_data` /
`btf_data_size` 等），我当时为了少装依赖关掉了 BTF —— 于是模块自带的 `struct module`
比内核的小 64 字节，内核按自己的 1088 字节去写/读，越界即崩。

**结论：必须保留 `CONFIG_DEBUG_INFO_BTF` + `CONFIG_DEBUG_INFO_BTF_MODULES`**（需要
`dwarves`/pahole；1.25 可用）。打开后尺寸回到 `0x440`，且与厂商 ko 的字段偏移
（重定位落在 0x8 / 0x30 / 0x58 / 0x80 / 0xa8，`name` 在 0x18）逐项一致。

顺带说明：`CONFIG_MODULE_SIG` 与 `CONFIG_MODULE_SIG_PROTECT` 都**不影响**这个尺寸
（我一度怀疑是它们，试过两者，尺寸没变）。

### 8.4 坑二：loader 的 `patch_level()` 解析失效

`tools/flasher/jni/loader.c` 里按「同版本线取 patch 最大」挑载荷：

```c
if (++seg == 2) {
        while (*in >= '0' && *in <= '9') { ... }   /* *in 还停在 '.' 上 */
        return v;                                   /* v 刚被重置成 0 */
}
```

第二段之后没有 `in++`，`while` 一次都不进，于是所有 `x.y.z` 都返回 0 —— 表里同时有
`6.1.155` 和 `6.1.182` 时永远挑到靠前的 155。修法是进入分支先跳过那个点。修完输出：

```
[+] 载荷 6.1.182 → /data/local/tmp/bnkrn.ko (316632 字节)
```

### 8.5 设备侧验证（6.1.138-android14，BNKRN v1）

```
# /proc/modules
bnkrn 434176 0 - Live 0x0000000000000000 (O)
# /sys/module/bnkrn/version
v1

# dmesg
[+] bnkrn driver_entry
bnkrn: layout task_struct={size=4800 mm=1440 usage=64 pid=1584 comm=2120} ...
[bnkrn-mmu] generation 失效监视就绪 hooks=3
[bnkrn-hide] kprobe 挂在 filldir64 addr=...
[bnkrn-hide] kprobe 挂在 filldir   addr=...
```

v3 功能逐项实测：

| 用例 | 结果 |
|---|---|
| `bnkrn_smoke`（自绑写 0xDEADBEEF + 读回、跨进程读 libc ELF 头） | 全部通过，`7f 45 4c 46 02 01 01 00` |
| 写未映射地址 `0x10` | `-14 EFAULT` |
| 写 libc 只读映射 `r--p` | `-13 EACCES`（上次把系统 libc 写坏的就是这种页，现在挡住了） |
| `bnkrn_test_ext diag` | `ops_total / 每 op avg·max ns / tr_inval / snap_changed` 全部有数 |
| 快照：libc 4 MiB 页 hash 基线 → 3 秒 → diff | `changed=7 回填=7` |
| 指针反查：`ptrscan <pid> <libc base> 0x2000000` | 扫完 13 GiB 地址空间，`结果=663` |
| `hidecfg` | `hooks=2`（filldir64 + filldir） |

### 8.6 结论

包里的 6.1.182 载荷就是从本机这条路径编出来的（含 v3 全部代码、`name=bnkrn`、
`version=v1`、零 CRC、strip 后 316 KB）。5.10 / 5.15 / 6.6 / 6.12 / 6.18 仍是官方
Ver.30.0 的原载荷（没设备验证，也没对应 config），要用同样的方式编的话，把对应
设备的 `/proc/config.gz` 丢给 `tools/build_wsl.sh` 即可。
---

## 九、复现工作流（GitHub Actions，2026-11-30）

### 9.1 仓库与分支

```
上游   : Aniansoda/BNKRN_drivers
fork   : fsq04116-oss/BNKRN_drivers
分支   : bnkrn-v1（已设为 fork 默认分支，否则 workflow_dispatch 找不到 workflow）
提交   : 27978c3  BNKRN v1: rename + v3 + packaging pipeline
         54d49ed  ci: use bnkrn.ko in workflow steps; bnkrndiag: include linux/mm.h
运行   : actions/runs/46396953345  — 6 个矩阵 + flasher 全部 success
```

> fork 的 Actions 默认不注册 workflow；`workflow_dispatch` 又要求 workflow 在
> 默认分支上。把 fork 默认分支指到 `bnkrn-v1` 一次解决两个问题：
> `gh api -X PATCH repos/<owner>/<repo> -f default_branch=bnkrn-v1`。

### 9.2 第一次跑挂的两个原因（都已修）

| 现象 | 原因 | 修法 |
|---|---|---|
| 5.10 / 5.15 在 `Build bnkrn module` 失败：`implicit declaration of 'kvzalloc'/'kvcalloc'/'kvfree'` | 这三个在旧内核里声明在 `linux/mm.h`，5.x 的 `linux/slab.h` 没有；`bnkrn_diag.c` 只包含了 slab.h | `bnkrn_diag.c` 补 `#include <linux/mm.h>` |
| 6.1 / 6.6 / 6.12 / 6.18 在 `Zero __versions` 失败：`No such file: drivers/bnkrn/bnkrn.ko` | 模块改名成 `bnkrn.ko`，workflow 后续步骤还按 `bnkrn.ko` 找 | workflow 里 `bnkrn.ko` → `bnkrn.ko`、artifact 前缀 `bnkrn-` → `bnkrn-`、`BNKRN_KVER_FORCE` → `BNKRN_KVER_FORCE` |

### 9.3 矩阵结果（run 46396953345）

| 以内核 | 产物 | 大小 |
|---|---|---|
| android12-5.10.198 | `bnkrn-5.10.198.ko` | 3,808,976 |
| android13-5.15.149 | `bnkrn-5.15.149.ko` | 3,913,800 |
| android14-6.1 | `bnkrn-6.1.155.ko` | 4,729,456 |
| android15-6.6 | `bnkrn-6.6.66.ko` | 2,647,192 |
| android16-6.12.58-device | `bnkrn-6.12.58.ko` | 2,954,168 |
| android17-6.18.21 | `bnkrn-6.18.21.ko` | 3,154,800 |
| flasher | `bnkrn-flash-arm64/bnkrn_flash` | 28,300,216 |

### 9.4 CI 产物 / 厂商 ko / 本机 ko 三方对比（6.1 线）

| 项 | 厂商 Ver.30.0 | CI（本次） | 本机 WSL |
|---|---|---|---|
| `.gnu.linkonce.this_module` | 0x440 | 0x440 | 0x440 |
| `name`（段内 +0x18） | bnkrn → 补丁后 bnkrn | bnkrn | bnkrn |
| `version=` | 2026.11 → 补丁后 v1 | v1 | v1 |
| `__versions` | 0（零 CRC） | 0 | 0 |
| vermagic 第一段 | 6.1.155 | 6.1.155 | 6.1.182（loader 运行期改成设备 release） |
| v3 代码 | 无 | 有 | 有 |

三方 `struct module` 尺寸与字段偏移完全一致，所以可以互相替换加载。

### 9.5 用 CI 产物重新打包

```powershell
gh run download 46396953345 -R fsq04116-oss/BNKRN_drivers -D E:\dsh\tmp\ci_dist
# 包里的 loader 直接用 CI 的 flasher 任务产物（它已经把 6 个 ko 加密内嵌好了）
Copy-Item E:\dsh\tmp\ci_dist\bnkrn-flash-arm64\bnkrn_flash <pkg>\驱动加载器\BNKRN-drivers-load.sh
```

本次生成的包：`out\BNKRN-driver驱动与对接文档 v1.zip`（21,326,497 字节），
loader 就是 CI 编的 28,300,216 字节那个，内嵌 6 个 CI 新编 ko。
---

## 十、载荷加密（v1 起）

### 10.1 先明确边界

`insmod`/`finit_module` 那一刻，明文必然在内存里；root 能 dump 内核（`/proc/kcore`、
内存扫描）、能 ptrace loader。所以加密**不能**做到"别人不能跑"，只能做到三件事：

1. 别人**拿不到**你的 ko（解包/strings 直接失效）
2. 别人**改不了**你的包（认证标签，改一个字节就拒）
3. 换个设备**解不开**（密钥掺了设备指纹）

### 10.2 现在的实现

```
master(32B, 编译期常量, 运行时异或掩码还原)
  ├─ HMAC(master, "enc|" + salt8) = k_enc0
  └─ HMAC(master, "mac|" + salt8) = k_mac0
        │  --bind "serial|fingerprint"
        ▼
     dev = SHA256(fp)
     k_enc = HMAC(k_enc0, dev)     k_mac = HMAC(k_mac0, dev)
        ▼
   ct  = ChaCha20(k_enc, nonce12, plain)
   tag = HMAC(k_mac, nonce12 || ct)[0:16]        ← 加密后认证
```

- 每条载荷**独立 salt + 独立 nonce**：同一份 ko 打两次包，密文也不同
- 校验失败只回一句"包被改过，或者这个包不是给这台设备的"，不给区分信息
- 解密后**不落盘**：`memfd_create` + `finit_module(2)`，明文只在内核里出现一次；
  内核这条路过不去（SELinux/老内核）才退回写文件 + `insmod`
- 明文字节用完立刻清零（含 key / tag 缓冲）

### 10.3 怎么用

```bash
# 普通包（任何机器都能解，和以前一样，只是多了认证）
python tools/mkpayload.py dist/bnkrn/*.ko -o tools/flasher/jni/payload.c

# 绑定到一台设备：别的机器拿到 loader 也解不开
FP=$(adb shell 'printf "%s|%s" "$(getprop ro.serialno)" "$(getprop ro.build.fingerprint)"' | tr -d '\r')
python tools/mkpayload.py dist/bnkrn/*.ko -o tools/flasher/jni/payload.c --bind "$FP"
```

打包机不需要连设备，只要拿到那台设备的 `ro.serialno` 和 `ro.build.fingerprint`。
换机 = 重新出包（这也是它的价值）。

### 10.4 验证（不依赖设备）

`tools/flasher/jni` 里的加密代码不依赖 Android，可以直接在 PC 上对拍：

- SHA-256 / HMAC 对 FIPS 与 RFC 2104 测试向量
- Python 加密 → C 解密，明文 SHA-256 必须一致
- 改 tag 一个 bit → 必须拒绝
- 换 fingerprint → 必须拒绝

（本次三条都过：`open rc=0`、`tamper rc=-1`、换设备 `rc=-1`，明文哈希与原文件相同。）

### 10.5 还能再往上加的四层

| 层 | 做法 | 代价 |
|---|---|---|
| 授权服务器 | loader 发指纹+卡密，服务端返回 wrapped key；主密钥根本不在二进制里 | 要一台服务器 + 联网 |
| 非对称包装 | 每台设备一对 X25519，服务端用公钥包内容密钥，私钥存 Keystore | 设备端密钥管理 |
| 水印 | 每个买家一份唯一字符串写进 ko 的 `.modinfo`（如 `distributor=xxx`），泄露可溯源 | 出包按人分 |
| loader 自身加固 | 控制流混淆（OLLVM）、key 不整块存（由代码路径分段算出）、`--strip-all` | 调试变难 |

### 10.6 不要指望的

- 挡不住有 root 的人**加载成功后** dump 内核镜像拿到模块
- 挡不住动态调试者在你 `bnkrn_open` 返回后下断点抓明文
- 挡不住别人自己写一个驱动

加密的正确定位：**提高复制成本 + 断掉"拿走就分发"的路**，不是防住所有人。