# BNKRN — Android ARM64 内核驱动

**中文** | [English](README.en.md) | [日本語](README.ja.md) | [Русский](README.ru.md) | [한국어](README.ko.md)

Android / Linux ARM64 内核态内存读写与调试框架
单模块 `bnkrn.ko`，十一个子系统，一套操作码，三条通讯通道
零 CRC 路线，全部白名单外符号运行时解析

---

## 关于

| 项目 | 信息 |
|---|---|
| 项目名 | BNKRN |
| 官网 | <https://bnkrn.jujue.sbs/> |
| 下载 | <https://bnkrn.jujue.sbs/download> |
| 版本记录 | <https://bnkrn.jujue.sbs/changelog> |
| 设备验证 | <https://bnkrn.jujue.sbs/verify> |
| 反馈 | 附内核版本、机型、`dmesg` 尾部 200 行 |


## 支持范围

| 内核 | 编译目标 | 状态 |
|---|---|---|
| 5.10.198 | bnkrn.ko | 已适配，零 CRC 路线 |
| 5.15.149 | bnkrn.ko | 已适配，零 CRC 路线 |
| 6.1 | bnkrn.ko | 已适配，零 CRC 路线 |
| 6.6.66 | bnkrn.ko | 真机回归过，零 CRC 路线 |
| 6.12.58 | bnkrn.ko | 真机 config 对齐，零 CRC 路线 |
| 6.18.21 | bnkrn.ko | 已适配，零 CRC 路线 |

架构 aarch64 / arm64
形态 可加载内核模块，`insmod` 加载、`rmmod` 卸载
产物 单文件 `bnkrn.ko`，全部子系统合并进一个模块，无依赖模块
源码 `kernel/` 共 8067 行，19 个 `.c` / `.h`

---

## 这一版改了什么

相对上一版，追踪面整体换过一轮

| 码位 | 旧 | 现 |
|---|---|---|
| `0x38..0x3D` | 预留 | 已撤销，不再定义 |
| `0x33` | — | `OP_STATS` 缓存统计 |
| 陀螺仪 | 单个执行断点常驻 | 执行断点定位 → **转 WRP 稳态**，X/Y 改写，Z 不进窗口 |
| 符号 | 直接引用 | 32 个白名单外符号全部 `register_kprobe` 运行时解析 |
| 兼容 | `#ifdef` 散在代码里 | 统一 `compat.h`，5.10 → 6.18 一份源码 |
| `0x50..0x51` | 6 个独立 opcode | **ACE 合并为 2 个**：`OP_ACE_SET` 统一设置，`OP_ACE_QUERY` 统一查询 |
| `0x51` | — | 新增 `ACE_QUERY_PKGNAME`，读 cmdline `argv[0]` 拿**完整包名**（不受 16 字节 comm 截断） |
| `0x57..0x59` | — | **页级执行补丁 hook**，同 VA 双物理页，取指走影子页、读取走原始页 |
| `0x5A..0x5B` | — | **跨进程共享物理页**，目标进程与调用者映射同一批页 |
| `0x60..0x6F` | — | **v3 扩展**：写校验+errno、诊断旁路、内存差异快照、指针反查、断点条件/动作、缓存 generation 失效、netlink 鉴权、隐藏上限可配 |

ETM 那条路已删除：Coresight 需要目标 SoC 打开时钟与 funnel，机型覆盖率不够，且观测不到数据本身

---

## BNKRN 命名

这一版把驱动从 `bnkrn` 改名为 **BNKRN**：

| 位置 | 旧 | 现 |
|---|---|---|
| 模块名（`lsmod` / `/sys/module` / `rmmod`） | `bnkrn` | `bnkrn` |
| ko 文件名 | `bnkrn.ko` | `bnkrn.ko` |
| misc 兜底节点 | `/dev/bnkrnc` | `/dev/bnkrnc` |
| 默认 ko 路径（hide 用） | `/data/local/tmp/bnkrn.ko` | `/data/local/tmp/bnkrn.ko` |
| 加载器 console 横幅 | `BNKRN` block font | `bnnb` block font + `@bnstr` |
| 内核加载横幅（dmesg） | 无 | 同一套 `bnnb` 六行方块字 |

源码侧是完整改名（`kernel/Makefile` 的 `obj-m += bnkrn.o`、全部 dmesg 前缀、路径、节点名）。

**已经编译好的 ko 改不了字符串长度**，所以打包期加了一个补丁脚本
`tools/rebrand_ko.py`：只把 `.gnu.linkonce.this_module` 里 `name[56]` 数组中的
`bnkrn` 写成 `bnkrn`（数组远大于字符串，不移动任何数据、不影响 CRC 与重定位）。
这样 CI 还没重编时，包里的 ko 也能以 `bnkrn` 加载、`rmmod bnkrn` 卸载；
CI 重编出真 `bnkrn` 之后脚本自动跳过（幂等）。

## 打包（与官方 Ver.30.0 同构）

```
BNKRN-driver驱动与对接文档 v1.zip
├── BNKRN-driver 驱动介绍.json
├── 驱动加载器/
│     └── BNKRN-drivers-load.sh        # arm64 自解压 ELF, 内嵌 6 个内核版本 ko
└── 驱动对接文档/
      └── BNKRN-对接头文件.h
```

```powershell
# 已有 CI 编出来的 ko
.\tools\pack_release.ps1 -Ko dist\bnkrn-6.1.155.ko

# 没有新 ko: 从旧包里抽载荷 → 改名 → 重新加密 → 重编 loader → 压包
.\tools\pack_release.ps1 -ReferenceLoader 'E:\path\BNKRN-drivers-load.sh'
```

**本机编 ko**（没有 CI 时）：`tools/build_wsl.sh <kernel-src> <device.config> <module-dir>`。
WSL2 + clang-19 + 设备自己的 `/proc/config.gz`，步骤与坑都写在
`docs/upgrade-v3.md` 第八节 —— 其中一条必须记住：**保留 `CONFIG_DEBUG_INFO_BTF*`**，
否则 `struct module` 会小 64 字节，装进手机直接 panic。
流水线：`tools/extract_payloads.py`（走 `.rela.dyn` 解出内嵌 ko）→
`tools/rebrand_ko.py`（模块名 `bnkrn`→`bnkrn`）→ `tools/mkpayload.py`
（ChaCha20 + base64 生成 `payload.c`）→ `tools/pack_release.ps1`
（NDK 编 loader、组装目录、压 zip）。设备侧验证用 `tools/device_test.ps1`。

---

## 快速开始

```bash
# 1 编译（GitHub Actions 一键出 ko）
#    仓库 Actions → build-bnkrn-ko → 选目标内核 → 下载 artifact

# 2 加载
su
insmod bnkrn.ko

# 3 看日志（先确认这条，符号解析结果都打在这里）
dmesg | grep -i bnkrn

# 4 卸载
rmmod bnkrn
```

编译产物路径 `kernel-src/drivers/bnkrn/bnkrn.ko`

加载后第一屏日志应能看到

```
bnkrn: sym use_mm=ffffffffxxxxxxxx/ffffffffxxxxxxxx
bnkrn: sym vmap=... filp=... hwbp=... misc=...
bnkrn: netlink unit=31
```

已预编译 `user/BNKRN-Drivers-6.6.ko`，六个版本的自解压安装包在 `user/BNKRN-Drivers-*.sh`

---

## 通讯通道

驱动同时实现三条通道，共用同一套操作码与同一分发入口 `bnkrn_dispatch_ioctl`
加载时按 `transport` 参数与探测结果择路

| transport | 通道 | 原理 | 说明 |
|---|---|---|---|
| 3 | netlink 私有协议 | 注册私有 `AF_NETLINK` 协议号，用户态 `socket(AF_NETLINK, SOCK_RAW, 31)` 发 `BNKRN_NL_MSG` | 默认首选，`/dev` 与 `/proc` 下无节点，不写任何内核对象 |
| 2 | 私有 misc 字符设备 | `misc_register` 注册字符设备 | 不碰 `/dev/null` 不碰 rodata，兼容性最好，代价是多一个设备节点 |
| 1 | `/dev/null` fops 重定向 | 把 `inode->i_fop` 指向模块内副本 | 兜底路径，需 `allow_fops_hook=1` 才允许，部分机型有卡死重启记录 |

netlink 常量

```
协议号默认 31         BNKRN_NL_DEFAULT_UNIT
消息魔数 0x574E4C31   BNKRN_NL_MAGIC  ("WNL1")
操作码基线 0x574E0000 BNKRN_OP_BASE
接收白名单           BNKRN_OP_BASE + 0x01 .. BNKRN_OP_BASE + 0xFF
```

白名单外的 op 一律丢弃不回包，避免任何意外输入被 dispatch 当成合法 cmd 深解引用

### 模块参数

| 参数 | 类型 | 默认 | 作用 |
|---|---|---|---|
| `transport` | int | 3 | `3`=netlink，`2`=misc 字符设备，`1`=/dev/null i_fop |
| `install_hook` | bool | 1 | 加载时是否立即安装通道 hook，`0`=只解析符号不动任何对象 |
| `allow_fops_hook` | bool | 0 | 是否允许回退到改 `/dev/null` 的 `inode->i_fop` |
| `hook_level` | int | — | 二分定位用 `0`=off，`1`=只重定向 fops，`2`=重定向并接管 ioctl/mmap，`3`=保留原 `.open` |
| `write_guard` | int | 1 | 写内存前 `find_vma` + `VM_WRITE` 校验，违例返回 `-EFAULT` / `-EACCES`；`0`=回退旧行为 |
| `write_verify` | int | 0 | 写后读回校验（≤64 字节），不一致返回 `-EIO` |
| `mmu_watch` | int | 1 | 用 `do_mmap`/`do_munmap`/`do_madvise` kprobe 让 VA→PA 缓存惰性失效；`0`=只靠 TTL |
| `auth_token` | ulong | 0 | 非 0 时 netlink 必须先 `OP_AUTH(token)` 才能发其它 op |
| `diag_verbose` | int | 1 | `0`=只回累计计数，`1`=另记失败/告警，`2`=全量 trace + 允许落盘 |
| `diag_path` | charp | `/data/local/tmp/bnkrn_trace` | `OP_DIAG_DUMP` 默认落盘路径 |
| `max_hidden_files` | uint | 16 | 同时隐藏的文件名上限（编译期上限 64） |
| `max_hidden_pids` | uint | 64 | 同时隐藏的 pid 上限（编译期上限 256） |
| `tr_ttl_ms` | int | 2000 | VA→PA 翻译缓存 TTL（generation 之外的兜底） |
| `tr_cache` | int | 1 | `0`=完全关闭翻译缓存（每次重新遍历页表） |

```bash
insmod bnkrn.ko transport=3 install_hook=1
insmod bnkrn.ko transport=0            # 只加载，不装通道，用于排查
```

---

## 操作码总表

高 16 位固定 `0x574E`（ASCII "WN"），低 16 位为序号
不与通用 `0x800` 系列示例驱动撞车

### 会话与内存

| 码 | 名称 | 参数 | 功能 |
|---|---|---|---|
| 0x01 | `OP_BIND` | pid | 绑定目标进程，缓存 `task_struct` |
| 0x02 | `OP_UNBIND` | 0 | 解绑并释放缓存 |
| 0x03 | `OP_READ_MEM` | `COPY_MEMORY*` | 单次读 |
| 0x04 | `OP_WRITE_MEM` | `COPY_MEMORY*` | 单次写 |
| 0x05 | `OP_READ_BATCH` | `PBATCH_REQUEST` | 批量读，一次 syscall 读多个离散地址 |
| 0x06 | `OP_WRITE_BATCH` | `PBATCH_REQUEST` | 批量写 |
| 0x07 | `OP_SET_MODE` | `MODE_REQUEST*` | 切换读取模式 FAST / SAFE |
| 0x08 | `OP_MODULE_BASE` | `MODULE_BASE*` | 取目标进程内某模块加载基址 |
| 0x33 | `OP_STATS` | `bnkrn_map_stats*` | 读页映射缓存与翻译缓存统计 |

### 隐藏

| 码 | 名称 | 功能 |
|---|---|---|
| 0x09 | `OP_HIDE_FILE` | 按 basename 隐藏文件与目录项，最多 16 条 |
| 0x0A | `OP_HIDE_PROCESS` | 隐藏进程目录项，最多 64 个 pid |
| 0x0B | `OP_UNHIDE_ALL` | 撤销全部隐藏 |
| 0x0E | `OP_KGSL_HIDE` | 在 kgsl 侧隐藏指定 pid |
| 0x0F | `OP_KGSL_HOOK` | 安装 kgsl hook |

### 陀螺仪

| 码 | 名称 | 功能 |
|---|---|---|
| 0x10 | `OP_GYRO_INSTALL` | 安装陀螺仪 hook，参数为目标 pid |
| 0x11 | `OP_GYRO_REMOVE` | 卸载 hook |
| 0x12 | `OP_GYRO_SET` | 设置目标角速度 x/y/z（rad/s，IEEE 754 位模式） |
| 0x13 | `OP_GYRO_ENABLE` | 开关篡改 |
| 0x2C | `OP_GYRO_STOP` | 暂停篡改，保留 hook |
| 0x2D | `OP_GYRO_RESUME` | 恢复篡改，断点丢失时自动重绑 |

### ACE 反检测伪装

| 码 | 名称 | 参数 | 功能 |
|---|---|---|---|
| 0x50 | `OP_ACE_SET` | `ACE_SET_REQUEST*` | 统一设置：目标 tgid + 伪装位 + 日志 + inte |
| 0x51 | `OP_ACE_QUERY` | `ACE_QUERY_REQUEST*` | 统一查询：统计 / 掩码 / 包名 |

两条 opcode 覆盖原来六个，功能一项没少。字段带「不变」哨兵，只改想改的那一项：

```c
typedef struct _ACE_SET_REQUEST {
    uint32_t tgid;      /* 0          = 不改 */
    uint32_t features;  /* 0xFFFFFFFF = 不改 */
    uint32_t verbose;   /* 0/1 = 关/开, 2 = 不改 */
    uint32_t inte;      /* 0 = 重建假节点, 1 = 只摘除, 2 = 不改 */
} ACE_SET_REQUEST;
```

查询用 `cmd` 分派，一次往返拿全：

| `cmd` | 常量 | 输出字段 |
|---|---|---|
| 1 | `ACE_QUERY_STAT` | `stat`（`ACE_STAT`，10 项计数 + 当前 features） |
| 2 | `ACE_QUERY_FEATURES` | `features` |
| 3 | `ACE_QUERY_PKGNAME` | `pkgname[256]`，按入参 `pid` 查 |

**为什么加包名查询** `task->comm` 只有 16 字节，`com.tencent.tmgp.sgame` 会被截成
`com.tencent.tmg`，拿它匹配必然误判。新接口直接读 `mm->arg_start` 起的 `argv[0]`，
拿到完整包名，进程重启后也能按包名重新绑 tgid，不用靠 pid 碰运气。

### 页级执行补丁 hook

| 码 | 名称 | 参数 | 功能 |
|---|---|---|---|
| 0x57 | `OP_PAGE_HOOK` | `PAGE_HOOK_REQUEST*` | 安装 / 移除页 hook |
| 0x58 | `OP_HOOK_VIEW` | `HOOK_VIEW_REQUEST*` | 切回数据视图，读原始字节 |
| 0x59 | `OP_PAGEHOOK_STAT` | `PAGEHOOK_STAT*` | 读页 hook 统计 |

```c
typedef struct _PAGE_HOOK_REQUEST {
    int32_t  pid;           /* 0 = 用已绑定会话 */
    uint32_t action;        /* 0 = REMOVE, 1 = INSTALL */
    uint64_t address;       /* 目标指令虚拟地址 */
    uint64_t patch_buffer;  /* 调用者进程中的补丁字节 */
    uint32_t patch_size;    /* 不能跨页, 上限 256 */
    uint32_t flags;         /* 必须为 0 */
} PAGE_HOOK_REQUEST;
```

### 跨进程共享物理页

| 码 | 名称 | 参数 | 功能 |
|---|---|---|---|
| 0x5A | `OP_MEM_ALLOC` | `SHAREMEM_REQUEST*` | 目标进程与本进程映射同一批物理页 |
| 0x5B | `OP_MEM_FREE` | `SHAREMEM_REQUEST*` | 释放记账 |

```c
typedef struct _SHAREMEM_REQUEST {
    int32_t  pid;             /* 0 = 用已绑定会话 */
    uint32_t protection;      /* PROT_READ / WRITE / EXEC 组合 */
    uint64_t size;            /* 请求字节数, 4KB 向上对齐 */
    uint64_t target_address;  /* 输出: 目标进程 VA */
    uint64_t caller_address;  /* 输出: 调用者进程 VA */
    uint64_t allocated_size;  /* 输出: 实际映射长度 */
} SHAREMEM_REQUEST;
```

`0x38..0x3D` 已撤销，不要在客户端里占位

### v3 扩展（0x60..0x6F）

按 DRIVER_PROMPT 的短板清单 + 升级路线补齐的一组能力。**旧号段语义一字未改**，
旧客户端不用动任何代码；新能力全部落在 `0x60..0x6F`。

| 码 | 名称 | 参数 | 功能 |
|---|---|---|---|
| 0x60 | `OP_SNAP_CREATE` | `SNAP_CREATE_REQUEST*` | 建内存差异快照（地址表 / 页 hash 两种模式） |
| 0x61 | `OP_SNAP_TAKE` | `int32_t*`（句柄） | 用当前值重建基线（增量 diff） |
| 0x62 | `OP_SNAP_DIFF` | `SNAP_DIFF_REQUEST*` | 与基线比对，返回 `[addr, old, new]` |
| 0x63 | `OP_SNAP_DESTROY` | `int32_t*`（句柄） | 销毁快照 |
| 0x64 | `OP_SNAP_INFO` | `SNAP_INFO*` | 读快照元信息 |
| 0x65 | `OP_PTRSCAN_START` | `PTRSCAN_START_REQUEST*` | 反查「谁指向 addr」（system_wq 异步） |
| 0x66 | `OP_PTRSCAN_GET` | `PTRSCAN_GET_REQUEST*` | 取结果 + 进度 |
| 0x67 | `OP_PTRSCAN_STOP` | 0 | 停止扫描 |
| 0x68 | `OP_DIAG` | `BNKRN_DIAG_REQUEST*` | 诊断旁路：每 op 统计 / 延迟 / 告警环 |
| 0x69 | `OP_DIAG_TRACE` | `BNKRN_TRACE_REQUEST*` | 分页取 trace 环（最多 512 条） |
| 0x6A | `OP_AUTH` | token | netlink 鉴权握手（`auth_token` 非 0 时必过） |
| 0x6B | `OP_HIDE_CFG` | `HIDE_CFG_REQUEST*` | 隐藏上限读写 + 溢出计数 |
| 0x6C | `OP_WRITE_BATCH_EX` | `BATCH_EX_REQUEST*` | 批量写 + **每项 errno** |
| 0x6D | `OP_BP_COND` | `BNKRN_BP_COND_REQUEST*` | 断点条件 / 动作掩码（wrpbp + clonebp） |
| 0x6E | `OP_CACHE_FLUSH` | flags | 手动失效 VA→PA / 页映射缓存 |
| 0x6F | `OP_DIAG_DUMP` | `BNKRN_DIAG_DUMP_REQUEST*` | 诊断落盘（verbose=2） |

配套的语义改动（不新增 opcode，但调用方会看到）：

1. `OP_WRITE_MEM` 失败不再一律 `-EFAULT`：未映射 `-EFAULT`、只读 VMA `-EACCES`、
   写后读回不一致 `-EIO`。写前走 `find_vma` + `VM_WRITE` 校验，
   往「进程里存在但语义错误」的地址写会**明确失败**而不是静默成功。
   模块参数 `write_guard=0` 可回退旧行为。
2. `OP_STATS` 保持不变；新增统计全在 `OP_DIAG`。
3. `OP_ACE_QUERY` 新增 `ACE_QUERY_INTE`（cmd=4），把 `inte` / `verbose` 的
   **真实生效值**读回来（`0`=接管重建假节点，`1`=只摘除，`0xFFFFFFFF`=从未设置）。
4. `OP_HIDE_FILE` / `OP_HIDE_PROCESS` 超上限不再静默失败：返回 `-ENOSPC`，
   计数进 `OP_DIAG`，上限可用 `OP_HIDE_CFG` 或 `max_hidden_files=` /
   `max_hidden_pids=` 调（编译期上限 64 / 256）。
5. VA→PA 缓存加了 generation：`do_mmap` / `do_munmap` / `do_madvise` 一旦动了
   被监视的 mm，旧缓存条目下一次查表直接 miss，不再返回「已释放物理页的内容」。

---

## 功能详解

### 1 会话绑定

`open` 之后调一次 `OP_BIND` 把 `task_struct` 引用缓存到 `driver_session`
之后每次读写不再走 `find_get_pid` + `get_pid_task`，省掉一次 pid 哈希查找与两次引用计数操作
`close` 时 `session_destroy` 释放引用
`mm` 不缓存，每次 `get_task_mm` 现取，规避 `exec` 换 `mm` 后的野指针

### 2 内存读写

**单次读写** 一次 ioctl 读写一段连续虚拟地址，跨页时逐页翻译

**批量读写** 一次 ioctl 传 N 个离散地址，N 次点读合并成 1 次 syscall
批量内部只取一次 `mm`，把 N 次 `mmgrab`/`mmput` 压到 1 次，多线程高频读时明显降 CPU 与锁竞争

**mmap 零拷贝** 把目标进程物理页 `remap_pfn_range` 映射进调用者地址空间
之后直接指针读写，零 ioctl，适合大块采样

**双模式读取**

| 模式 | 实现 | 优点 | 缺点 |
|---|---|---|---|
| `MODE_FAST` | `phys_to_virt` 直读 + `memcpy` | 高性能、低发热 | 可能被 cache 侧信道探测 |
| `MODE_SAFE` | `ioremap_nocache` + `__flush_dcache_area` | 无缓存，防侧信道 | 慢、发热 |

**页映射缓存** 读物理页时复用已有映射，带命中/淘汰统计，`OP_STATS` 可读

**VA→PA 翻译缓存** 同一虚拟地址反复读时省去页表遍历，统计项 `tr_hits` / `tr_misses`

**swap 兜底** 遇到 `!pte_present`（swap entry 或未映射）时用 `get_user_pages_remote(FOLL_GET)` 做读 fault 换入后重译
用 `FOLL_GET` 而非 `FOLL_WRITE`，避免对只读映射触发 COW 副作用

**跨页正确性** 按 `PAGE_SIZE - (addr & (PAGE_SIZE-1))` 分段，每段单独翻译，不在页边界上读错物理页

**缓存别名修复** 写目标进程内存后 GPU / ION 缓冲区读到旧值会导致黑屏
普通 RAM 走线性映射直读（与进程页表同为 WB cache，ARM64 PIPT 物理索引天然一致），写后 `__flush_dcache_area` 回写主存

### 3 模块基址

`OP_MODULE_BASE` 传模块名，遍历目标进程 `mm` 的 `vm_area_struct` 找对应 ELF 的加载基址
6.1 之前手写链表遍历，6.1 之后走 maple tree VMA 迭代器，`compat.h` 里用 `KH_HAVE_VMA_ITER` 分流
`get_module_base` 亦供内核内部调用

### 4 隐藏

**文件隐藏** 钩 `filldir64`（回退 `filldir`），在 `pre_handler` 把目标目录项名字改成 `.` 且 `namlen=1`，目录列表里不再出现原名
按 basename 匹配，最多 16 条

**进程隐藏** 同一 hook 里按纯数字 PID 匹配目录项，最多 64 个

**kgsl 隐藏** 在 GPU kgsl 侧隐藏指定 pid，配合 `kgsl_hook_install` 使用

**全撤** `OP_UNHIDE_ALL` 一次清空文件与进程隐藏表

隐藏为什么用 kprobe Android GKI 5.x+ 带 kCFI 与只读 rodata，直接改函数头会触发 CFI 校验崩溃或写保护异常
kprobe 走内核断点机制注册回调，不写代码段，天然绕过 CFI

符号延迟注册 首次 `hide_*` 时才按候选表（`filldir64` → `filldir`）注册，符号不可见也不会导致加载失败

### 6 陀螺仪

控制方式不是用户态 `/dev/uinput` 注入，而是内核态 hook 系统库的 BitTube 出口

```
目标符号 android::BitTube::sendObjects(sp<BitTube> const&, void const*, size_t, size_t)
候选模块 libsensor.so → libsensorservice.so → libui.so
```

定位流程 `filp_open` + `kernel_read` 读目标 ELF，解析 `.dynsym` 取符号偏移，加上目标进程里对应模块的加载基址得到运行时地址
`sendObjects` 参数（arm64）`x1` = events 数组、`x2` = count，`x0` 是 tube，不参与数据定位

两阶段追法

1. **定位阶段** 在 `sendObjects` 上挂执行断点，第一次命中时把 events 缓冲区地址学下来
2. **稳态阶段** 立刻摘掉执行断点，改成 `LEN_8` 的写观察点盯住 `data[0..1]`

稳态只剩一个 WRP，system_server 里不再有执行断点，命中频率从「每次 sensor 批量」降到「每次改写」
从自己的 overflow handler 里注销 perf 事件会死锁，所以切换动作放在 `gyro_set_velocity`（进程上下文，每帧一次）

事件布局（`sensors_event_t`，0x68 字节）

```
0x00 version | 0x04 sensor | 0x08 type | 0x10 timestamp
0x18 float data[16] | 0x58 flags
```

type 认 `SENSOR_TYPE_GYROSCOPE`(4) 与 `SENSOR_TYPE_GYROSCOPE_UNCALIBRATED`(16)
两个的 x/y/z 都在 `data[0..2]`，改写方式一致
NDK 的 `ASensorEvent` 把 type 挪到 `0x04`，所以代码先试 `0x08` 再试 `0x04`

**Z 轴不动是结构性的**，不是靠参数控制：执行断点写 8 字节在 `+0x18`，WRP 窗口 `LEN_8` 覆盖 `data[0..1]`，客户端掩码 `0x3`
`+0x20`（z）从头到尾没进过任何写窗口

WRP 递归安全 自己的 `copy_to_user_nofault` 会再次触发观察点
用 `user_mode(regs)` 加 per-CPU `gyro_wrp_busy` / `wrpbp_busy` 双重挡

`gyro_stop` / `gyro_resume` 只是暂停与恢复篡改，hook 不断开
`gyro_remove` 才真正卸载
目标进程退出时 `gyro_resume` 返回 `-ESRCH`，未安装时返回 `-ENODEV`，均为幂等

### 7 影子页与内核写保护

**影子页 PTE 操作** `bnkrn_shadow_pte_set` / `bnkrn_shadow_pte_get`
遍历目标 `mm` 页表定位 PTE，按 `(old & ~mask) | (val & mask)` 改写并刷 TLB，用于页权限微调
物理地址字段用 `KH_PTE_PA_MASK` 取，新 PTE 用 `KH_PHYS_TO_PTE` 拼
52 位 PA 的机器上物理地址高 2 位在 PTE 的 `[9:8]`，直接 `| page_to_phys()` 会写坏页表项

**内核镜像写保护绕过** `bnkrn_force_kernel_page_rw` / `bnkrn_kernel_page_ro_state`
`set_memory_rw` 不接受内核镜像地址，这里自行走页表把镜像页改成可写
`ro_state` 只读探测 校验整条页表路径后读叶子 AP[2]，不写页表即可判定只读状态

### 8 ACE 反检测伪装

目标只有 `OP_ACE_SET` 指定的那个 tgid 会被处理，其他进程走原始路径
每个 feature bit 独立开关，由 `OP_ACE_SET_FEATURES` 一次性写入，低 10 位有效

| bit | 宏 | 挂点 | 处理方式 |
|---|---|---|---|
| 0 | `ACE_F_MAPS` | `show_map_vma` | 命中行从 `seq_file` 里滤掉 |
| 1 | `ACE_F_MODS` | `m_show` | `/proc/modules` 行过滤 |
| 2 | `ACE_F_KSYM` | `kallsyms_expand_symbol` | 命中符号名清空 |
| 3 | `ACE_F_TRACERP` | `proc_pid_status` | `TracerPid` 写 0 |
| 4 | `ACE_F_FS` | `do_sys_openat2` / `do_faccessat` / `vfs_statx` | 路径指针置 `NULL` 走 `-EFAULT` |
| 5 | `ACE_F_COMM` | `proc_task_name` | 命中线程名过滤 |
| 6 | `ACE_F_PORT` | `__sys_connect` | 调试端口连接阻断 |
| 7 | `ACE_F_PROP` | `mmap_region` | 属性区共享映射识别计数 |
| 8 | `ACE_F_FD` | `do_sys_openat2` | `/proc/<pid>/fd` 目录枚举阻断 |
| 9 | `ACE_F_SMAPS` | `show_smap` | smaps 段级过滤 |

**顺序** 先 `ace_set(pid)` 绑定目标，再 `ace_set_features(mask)` 打开需要的位
两个方法内部都拼 `ACE_SET_REQUEST` 发同一条 `OP_ACE_SET`，调用方式不变
`ace_get_stat` 回读 10 个计数器，确认每一项是否真的命中过
计数为 0 说明该挂点没被走到，通常是 symbol 名在该内核版本上变了，看 `dmesg` 里的解析结果

**bit 7 / 8 / 9 是后加的** 分别覆盖属性区识别、fd 目录枚举、smaps 段过滤
这三条都要求目标进程正在被读取时才计数，空闲时保持 0 属正常

**`ace_enable_feature(bit, on)`** 是单个位的便捷包装，内部先读后写，不是原子操作
多线程改不同位时自己加锁，或者直接用 `ace_set_features` 一次写完整掩码

**OnePlus `inte` 节点** `ace_inte(0)` 重建三个假节点，`ace_inte(1)` 只摘除不重建
非 OnePlus 机型上返回 `-ENODEV`，可以先试一次再决定是否走这条

### 9 页级执行补丁 hook

同 VA 双物理页，不占 BRP/WRP 硬件断点寄存器，不改原始页字节：

| 页 | PTE | 谁访问 |
|---|---|---|
| 原始页 | `USER \| RDONLY \| UXN \| PXN` | 用户读取，读到补丁前字节 |
| 影子页 | `PXN`（无 `USER`，PX 放开） | CPU 取指，跑补丁后的指令 |

切换完全由异常驱动，用户态无感：

```
取指命中原始页  → IABT (ESR.EC=0x20/0x21) → 切影子页 → 重试取指 → 执行补丁
用户读取命中影子页 → DABT (ESR.EC=0x24/0x25) → 切回原始页 → 重试 → 读到原字节
```

`do_mem_abort` / `brk_handler` 都被 `NOKPROBE` 保护，挂在上游
`el0t_64_sync_handler`，用 `read_sysreg(far_el1/esr_el1)` 取故障现场。
`far/esr` 不能从 `regs->regs[0]/regs->regs[1]` 拿，那是用户 x0/x1。

**两处保护挂点**

| 挂点 | 为什么 |
|---|---|
| `do_mprotect_pkey` | mprotect 会按 VMA 重建 PTE，此刻挂影子页会被改成用户可读，补丁字节直接泄露 |
| `mmput` | 进程退出前把挂影子页的那些页先切回原始页 |

**异常环保护** 同一页在 `HZ/4` 窗口内异常次数超过 16，退到兜底态（原始页放宽为可读可执行），
放行原始行为，避免「切页 → 再异常 → 再切页」的死循环把看门狗拖到重启。

**与 clonebp 的关系** clonebp 在影子页写 `BRK` 做断点，命中后记录/改寄存器；
这里不写 BRK、不记录、不改寄存器，只持续替换执行内容。两者按页命中各自分流，可同时开着。

```cpp
uint8_t patch[] = {0x1F, 0x20, 0x03, 0xD5};   /* nop */
w.page_hook(0x7f00001000, patch, sizeof(patch));
w.page_set_view_data(0x7f00001000);           /* 想读原始字节时先切回 */
w.page_unhook(0x7f00001000);
```

### 10 跨进程共享物理页

目标进程和调用者进程各建一段 VMA，映射同一批物理页：

```
alloc_page 拿页
  → kthread_use_mm(target_mm) + vm_mmap() 在目标进程建匿名 VMA
  → remap_pfn_range() 把我们的页顶掉匿名页
  → 调用者进程同样处理（current->mm 直接用）
```

进程上下文的 `current->mm` 不能直接换，会打乱 `mm_users` 计数，且 `vm_mmap` 内部还要拿
`mmap_write_lock` 会死锁，所以放独立 kthread 里 `kthread_use_mm`。

`zap_page_range_single` 不导出给模块，这里不显式 zap：`remap_pfn_range` 会重写该范围 PTE。

```cpp
uintptr_t tva = 0;
uintptr_t cva = w.share_alloc(4096, PROT_READ | PROT_WRITE, &tva);
memcpy((void *)cva, "payload", 7);   /* 目标进程 tva 处立即可见 */
w.share_free(tva);
```

**限制** `vm_munmap` / `do_munmap` 都不导出给模块，`share_free` 只清记账、不撤 VMA。
VMA 由目标进程自行 `munmap` 或进程退出时回收；在 region 存续期内页一直有效，不会出现释放后访问。

---

## 符号策略：零 CRC + 运行时解析

两条腿走路，缺一条都装不上真机

### 零 CRC

编译完成后把 `__versions` / `__version_ext_crcs` / `__version_ext_names` 三个段长度清零
内核 `check_version()` 因此整段跳过符号 CRC 比对，只留一次 `pr_warn_once`
同时 `__versions` 段存在使 `same_magic(has_crcs=1)` 只比较 vermagic 第一个空格之后的尾巴 `SMP preempt mod_unload modversions aarch64`

| 内核 | 文件 | 版本表为空时的分支 | `same_magic` 第三参 |
|---|---|---|---|
| 5.10.198 | `kernel/module.c` | `Broken toolchain` → `return 1` | `info->index.vers` |
| 5.15.149 | `kernel/module.c` | 同上 | 同上 |
| 6.1 | `kernel/module/version.c` | 同上 | 同上 |
| 6.6.66 | `kernel/module/version.c` | 同上 | 同上 |
| 6.12.58 | `kernel/module/version.c` | 同上，另有 ext 表分支 | 同上 |
| 6.18.21 | `kernel/module/version.c` | 同上，另有 ext 表分支 | 同上 |

适配边界 这条路省掉的是「符号 CRC 必须逐台一致」，不是 vermagic
尾巴（`SMP preempt mod_unload modversions aarch64`）仍要与目标内核逐字一致
所以同一个 ko 能覆盖同系列、同配置特征的不同机型与不同 `LOCALVERSION` 前缀
跨系列（6.1 的 ko 装到 6.12）仍会被 `bad vermagic` 拒掉
前提仍是 config 与真机同构，否则 CFI 类型哈希与结构体布局不符会加载成功然后崩

真机 vermagic

```
6.12.58-android16-6-g7704a1ae279b-ab15213644-4k SMP preempt mod_unload modversions aarch64
```

### 运行时符号解析

GKI 冻结 KMI，vendor 模块只能引用白名单交集里的符号
本驱动用到的 32 个函数不在交集里，一路直接引用就会

```
bnkrn: Unknown symbol kthread_use_mm (err -2)
```

`err -2` 是 ENOENT，导出表里根本没有这个名字，`insmod` 直接失败
所以这些函数统一改走 `sym.c`：`register_kprobe`（白名单内）按符号名取地址，编译期不产生 CRC 引用

```
mm/进程   mmput  kthread_use_mm  kthread_unuse_mm  remap_pfn_range
vmap      __get_vm_area_caller  free_vm_area  vunmap  ioremap_page_range  iounmap
页表      set_memory_rw  set_memory_ro  contpte_ptep_get  __arch_clear_user
文件      filp_open  kernel_read  file_path
设备      misc_register  misc_deregister
netlink   netlink_kernel_create  __netlink_kernel_create  netlink_kernel_release
          __netlink_kernel_release  netlink_unicast  __alloc_skb
断点      register_user_hw_breakpoint  unregister_hw_breakpoint
          register_wide_hw_breakpoint  unregister_wide_hw_breakpoint
浮点      fpsimd_preserve_current_state
nofault   copy_from_user_nofault  copy_to_user_nofault
```

解析结果在加载时打进 dmesg，解析失败的会打 `bnkrn: ... 未解析到`
对应能力降级但不影响加载

### 兼容层

`compat.h` 一处收口，5.10 到 6.18 一份源码

| 项 | 分界 | 处理 |
|---|---|---|
| `mmap_lock` | 5.8 | `mmap_read_lock` ↔ `down_read(&mm->mmap_sem)` |
| `kmap_local_page` / `kunmap_local` | 5.11 | 退到 `kmap_atomic` / `kunmap_atomic` |
| `ptep_get` | 5.10 | 无此函数时直接 `*(ptep)` |
| maple tree VMA 迭代 | 6.1 | `KH_HAVE_VMA_ITER` |
| `get_user_pages_remote` 元数 | 5.9 / 6.5 | 三个分支 |
| `__flush_dcache_area` | 5.11 | `dc civac` 内联序列 |
| `arm64_use_ng_mappings` | 6.1 / 6.6 / 6.12 | 逐版本取值 |
| `PTE_ADDR_MASK` | 5.11 删除 | `KH_PTE_PA_MASK` 四级收敛 |
| 物理地址进 PTE | 52 位 PA | `KH_PHYS_TO_PTE` 按位形拼 |
| 版本头 | 6.10 删除 `linux/version.h` | 引 `generated/uapi/linux/version.h` |

---

## 用户态对接

| 文件 | 作用 |
|---|---|
| `user/BNKRN-对接头文件.h` | 一个 `c_bnkrn` 类包含全部能力：读写 / 批量 / 帧缓存 / 快照 / 隐藏 / kgsl / 陀螺仪 / 克隆页断点 / ACE 伪装 / 页 hook / 共享页 |
| `user/BNKRN-drivers-netlink_v1.3.0.zip` | netlink 通道客户端示例 |
| `user/BNKRN-Drivers-*.sh` | 各内核版本自解压安装包（5.10 / 5.15 / 6.1 / 6.6 / 6.12 / 6.18） |
| `user/BNKRN-Drivers-6.6.ko` | 6.6 预编译模块 |
| `user/1.sh` | 装包脚本 |

客户端最小流程

```cpp
#include "bnkrn.hpp"

c_bnkrn &d = c_bnkrn::instance(target_pid);   // 默认 netlink unit 31
int v = d.read<int>(base + 0x10);
d.write<int>(base + 0x10, 123);

d.frame_begin();                            // 一帧内同地址只读一次
uint64_t hp = 0;
d.frame_read(base + 0x100, hp);

d.snap_start(base + 0x200, 60);             // 后台 60Hz 刷新
uint32_t cur = d.snap_value<uint32_t>();
d.snap_stop();

/* ACE 伪装 + 完整包名 */
char pkg[256];
d.ace_get_pkgname(pid, pkg, sizeof(pkg));   // "com.xxx.yyy", 不受 comm 截断
d.ace_set(pid);
d.ace_set_features(0x3FF);                  // 10 位全开
d.ace_inte(0);                              // OnePlus inte 节点接管

ACE_STAT st;
d.ace_get_stat(&st);                        // 回读 10 项命中计数

/* 页级执行补丁 hook */
uint8_t nop[] = {0x1F, 0x20, 0x03, 0xD5};
d.page_hook(addr, nop, sizeof(nop));        // 影子页执行 patch
d.page_set_view_data(addr);                 // 读原始字节
PAGEHOOK_STAT ph;
d.page_hook_stat(&ph);
d.page_unhook(addr);

/* 跨进程共享物理页 */
uintptr_t tva = 0;
uintptr_t cva = d.share_alloc(4096, PROT_READ | PROT_WRITE, &tva);
memcpy((void *)cva, "payload", 7);          // 目标进程 tva 立即可见
d.share_free(tva);
```

`sizeof(c_bnkrn)` 约 48 KB，其中 47 KB 是帧缓存表（2048 槽）
局部实例建议 `new` 到堆上


---

## 编译

### 方式 A — GitHub Actions（推荐）

```
Actions → build-bnkrn-ko → Run workflow → 选内核 → 下载 artifact
```

当前矩阵六行，**全部走零 CRC 路线**（`zero_versions: "1"`）

```
android12-5.10.198
android13-5.15.149
android14-6.1
android15-6.6.66
android16-6.12.58-device      真机 config 对齐
android17-6.18.21
```

### 方式 B — 本地交叉编译

```bash
export ARCH=arm64
export CROSS_COMPILE=aarch64-linux-gnu-
export LLVM=1 LLVM_IAS=1
make -j"$(nproc)" M=kernel modules
```

工具链要求 clang 14 及以上（5.x 需要无前缀 LLVM 工具），或 aarch64-linux-gnu-gcc
内核用 `-mgeneral-regs-only` 编译，裸汇编里的 FP/SIMD 必须写成 `.inst`，助记符形式只有 gcc 会放过

### 辅助工具

| 工具 | 用途 |
|---|---|
| `tools/dump_kcrc.py` | `dump` / `harvest` / `merge` / `check` / `diff` / `count` 内核 CRC 表操作 |
| `tools/fix_versions.py` | 按 symvers 表重写 `__versions` 里的 CRC |
| `tools/fix_vermagic.py` | 把 `.modinfo` 移到文件尾并写入目标 vermagic |
| `tools/extract_installer_ko.py` | 从自解压安装包 `.sh` 里抠出内置 ko 与 CRC 表 |
| `tools/zero_versions.py` | 零 CRC 路线 版本段长度清零（`-n` 只看不改，就地改自动留 `.bak`） |
| `tools/harvest_kcrc.sh` | 从真机 vendor 模块批量采集 CRC 表 |
| `tools/bnkrnbench.cpp` | 读写通道压测与发热对比 |
| `tools/btf_offsets.py` | 从 BTF 取结构体偏移 |
| `tools/pad_info.sh` / `pad_pack.sh` / `pad_probe.sh` | 机型信息采集、打包、探测 |
| `tools/diag_lockup.sh` | 死机现场采集 |
| `extract_symvers.py` | 从 ko 里抽 symvers |

---

## 目录结构

```
BNKRN_driver/
├── kernel/                 内核模块源码（8067 行）
│   ├── entry.c             加载入口、通道安装、ioctl 分发
│   ├── memory.c            内存读写、页表翻译、页映射缓存、mmap
│   ├── process.c           模块基址、进程相关
│   ├── hide.c              文件与进程隐藏（kprobe）
│   ├── gyro.c              陀螺仪 hook（exec bp → WRP 稳态）
│   ├── kgsl.c              GPU kgsl hook
│   ├── ace.c               ACE 反检测伪装（10 个 kprobe）+ 包名查询
│   ├── pagehook.c          页级执行补丁 hook（同 VA 双物理页）
│   ├── sharemem.c          跨进程共享物理页
│   ├── nlcomm.c            netlink 私有通道与 op 白名单
│   ├── sym.c               32 个白名单外符号的运行时解析
│   ├── bnkrn_diag.c/.h       v3 诊断旁路（op 统计 / trace 环 / 告警环 / 落盘）
│   ├── mmuwatch.c/.h       v3 VA→PA 缓存 generation 失效（map 变动 kprobe）
│   ├── bnkrn_snap.c/.h       v3 内存差异快照（地址表 / 页 hash）
│   ├── ptrscan.c/.h        v3 指针反查（system_wq，不建线程）
│   ├── cond.c/.h           v3 断点条件 / 动作掩码
│   ├── hide.h              隐藏模块原型
│   ├── comm.h              操作码与协议结构
│   ├── compat.h            内核版本兼容层（5.10 → 6.18）
│   ├── memory.h / gyro.h / nlcomm.h / process.h / kgsl.h / sym.h
│   ├── pagehook.h / sharemem.h
│   ├── Kconfig
│   └── Makefile
├── user/                   用户态对接头文件、客户端、安装包
├── docs/upgrade-v3.md      v3 升级说明（对照 DRIVER_PROMPT 的逐条实现）
├── tools/                  编译与真机辅助脚本
│   ├── extract_payloads.py 从旧 loader 里解出内嵌 ko（走 .rela.dyn）
│   ├── rebrand_ko.py       ko 模块名 bnkrn → bnkrn（幂等）
│   ├── mkpayload.py        ko → ChaCha20 + base64 → payload.c
│   ├── pack_release.ps1    一键打包（NDK 编 loader + 组装 + zip）
│   ├── device_test.ps1     设备侧一键加载 / 验证
│   └── bnkrn_test_ext.c     v3 专项测试客户端
├── .github/workflows/      CI 交叉编译
├── CHANGES.md              逐轮改动与真机实证记录
├── CHANGELOG.md            早期里程碑
├── HOOKPTE-对照.md          hook 实现对照
├── README.md               中文（本文件）
├── README.en.md / README.ja.md / README.ru.md / README.ko.md
└── LICENSE
```

---

## 排错

| 现象 | 先看 |
|---|---|
| 加载被拒 `Unknown symbol ... (err -2)` | 该符号没导出，改走 `sym.c` 运行时解析 |
| 加载被拒 `disagrees about version of symbol` | CRC 与真机不符，走零 CRC 路线或重编 |
| 加载被拒 `version magic ... should be` | vermagic 与真机不一致 |
| `insmod` 后无任何通道 | `dmesg` 找 `transport`、`misc_register`、`netlink` |
| 打开通道后卡死重启 | `transport=2`，不要用 `allow_fops_hook=1` |
| 读到的数据是旧值 | 切 `MODE_SAFE`，检查目标是否为 GPU / ION 缓冲 |
| 隐藏无效 | `CONFIG_KALLSYMS_ALL` 是否开启，`filldir64` 是否可见 |
| 陀螺仪不动 | 目标进程是否为读 sensor 的那个，`sendObjects` 是否解析到，`dmesg` 里 WRP 是否 armed |
| 影子页命中后目标跑飞 | 检查 `KH_PTE_PA_MASK` / `KH_PHYS_TO_PTE` 与真机 PA 位宽是否匹配 |

关键日志关键字

```
bnkrn:
bnkrn: misc_register
bnkrn: netlink
bnkrn: sym use_mm
filldir64
gyro
bp: all off
```

---

## 已知限制

- 隐藏功能依赖目标内核符号可见性，`CONFIG_KALLSYMS_ALL` 未开时 `filldir64` 查不到
- `/dev/null` fops 通道在部分机型上有卡死重启记录，默认不启用
- 零 CRC 路线只跳过符号 CRC，不跳过 vermagic 尾巴比对，也不跳过 CFI 与结构体布局校验
- 零 CRC 不跨内核系列生效，6.1 的 ko 不能装到 6.12，尾巴不一致会被 `bad vermagic` 拒掉
- 6.12.58 之前的产物依赖 `tools/device/` 里的设备 config 与 CRC 表，换机型需重新采集

---

## 版本历史

最近八轮（第五十轮 → 第五十七轮）

| 轮次 | 内容 |
|---|---|
| 五十 | Keep 客户端把新能力全部接上 |
| 五十一 | 切换追踪方式时的 stack corruption |
| 五十二 | `entry.c` dispatch 整段重复 + 三处编译/逻辑缺陷 |
| 五十三 | `breakpoint.c` 编译错误与缺失符号 |
| 五十四 | arm64 内核不让碰浮点寄存器，改 `.inst` 原始编码 |
| 五十五 | 5.10 / 6.12 / 6.18 三套内核的移植差异（`kmap_local_page`、`PTE_ADDR_MASK`） |
| 五十六 | 6.10 之后没有 `include/linux/version.h`，改引生成头 |
| 五十七 | `kthread_use_mm` / `kthread_unuse_mm` 未导出，改运行时解析 |
| 五十八 | ACE 六个 opcode 合并为两个，新增完整包名查询 |
| 五十九 | 新增页级执行补丁 hook 与跨进程共享物理页 |

详细逐轮改动、真机证据与未完成项见 `CHANGES.md`
性能与发热对比见 `tools/bnkrnbench.cpp`
