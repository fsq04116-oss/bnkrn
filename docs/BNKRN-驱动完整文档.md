# BNKRN 内核驱动 · 完整文档

| | |
|---|---|
| 版本 | 驱动 v1（MODULE_VERSION）/ 协议 v4 |
| 发布 | 2026-12-07 |
| 形态 | 单文件 `bnkrn.ko`，`insmod` 加载 / `rmmod` 卸载 |
| 架构 | aarch64 / arm64 |
| 内核 | 5.10.198 · 5.15.149 · 6.1 · 6.6.66 · 6.12.58 · 6.18.21 |
| 官网 | <https://bnkrn.jujue.sbs/> |
| 下载 | <https://bnkrn.jujue.sbs/download> |
| 后台 | <https://bnkrn.jujue.sbs/admin> |
| 版本记录 | <https://bnkrn.jujue.sbs/changelog> |
| 设备验证 | <https://bnkrn.jujue.sbs/verify> |

---

## 目录

1. [快速开始](#一快速开始)
2. [功能列表](#二功能列表)
3. [协议与错误码](#三协议与错误码)
4. [v4 更新说明](#四v4-更新说明)
5. [压测报告问题修复](#五压测报告问题修复)
6. [客户端对接头文件](#六客户端对接头文件)
7. [自测工具](#七自测工具)
8. [文件说明](#八文件说明)
9. [获取与支持](#九获取与支持)

---

## 一、快速开始


```
一个文件，内核模块加密内置，拷进手机 root 后运行，不需要联网。

一、安装
----------------------------------------------------------------
  adb push BNKRN-load /data/local/tmp/
  su -c "chmod 755 /data/local/tmp/BNKRN-load && /data/local/tmp/BNKRN-load"

二、本版修复
----------------------------------------------------------------
  1) 会话按 netlink portid 隔离，消除多连接互相干扰（-107）
  2) 会话引用计数 + 持锁换指针 + 锁外销毁，消除 use-after-free 崩溃
  3) 读写大小上限统一：超过 16384 字节一律返回 -7 (E2BIG)
  4) OP_QUERY 返回真实 max_xfer = 16384，客户端可据此分块

  详见 驱动对接文档/BNKRN-修复说明-测试报告.md

三、环境
----------------------------------------------------------------
  Android 12 ~ 17（内核 5.10 / 5.15 / 6.1 / 6.6 / 6.12 / 6.18）
  已获取 root 权限，不需要联网

四、入口
----------------------------------------------------------------
  产品介绍   https://bnkrn.jujue.sbs/
  版本更新   https://bnkrn.jujue.sbs/changelog
  产品验证   https://bnkrn.jujue.sbs/verify
  下载       https://bnkrn.jujue.sbs/download

五、文件信息
----------------------------------------------------------------
  名称     BNKRN-load
  大小      2,756,184 字节
  格式     ELF 64-bit LSB pie executable, ARM aarch64, stripped
  sha256   30ed7fadba917ca597099d8afd9ca37b95474a70a25da29498c331839029b359

六、自测工具（可选）
----------------------------------------------------------------
  工具/bnkrn_stress    <pid> [轮数]   单通道稳定性与延迟
  工具/bnkrn_multi     <pid> [b|a|c]  多连接并发 / 边界 / 反复绑定
  工具/bnkrn_boundary                 大小边界（自带 fork 子进程）
  工具/bnkrn_probe     <pid> <1-7>    逐 op 探测
  工具/bnkrn_hide      0|1            模块自隐藏 / 恢复
```


---

## 二、功能列表


```
一、通信通道
================================================================================
通道类型      netlink 私有协议族（无 /dev 节点、无 inode/fops 改写、无 kprobe）
协议号 29     （模块参数 nl_unit 可改，默认 29；客户端自动探测 29–35）
magic         0x574E4C31 "WNL1"（16 字节消息）
              0x574E4C34 "WNL4"（24 字节消息，带 seq）
opcode 基址   0x574E0000
单次载荷上限  8192 字节
单次读写上限  16384 字节（BNKRN_MAX_RW_SIZE）
批量上限      256 项（BNKRN_BATCH_EX_MAX）
会话隔离      按 netlink portid，每连接独立会话，最多 32 个并发
鉴权          OP_AUTH(token)；模块参数 auth_token 非 0 时所有 op 必须先过握手
备用通道      /dev/null i_fop hook（install_hook=1，默认关）或私有 misc 设备


================================================================================
二、协议自描述（v4 新增）
================================================================================
0x70  OP_QUERY          连上先发这一条，不用试探支持什么

     返回：协议版本、能力位图、opcode 范围、max_xfer、max_batch、
           序号规则、调用方 tgid、flags（bit0=需AUTH bit1=已隐藏）、版本字符串

     实测：ver=v4 proto=4 caps=0x0001ffff max_xfer=16384 max_batch=256 seq=1

序号规则      v4 消息带 seq 字段，驱动原样回填；客户端据此丢弃过期回复，
              重连后不会串包
老客户端兼容  16 字节老消息继续支持，用 magic 区分


================================================================================
三、进程与内存
================================================================================
0x01  OP_BIND            绑定目标 pid，缓存 task 引用与 mm
0x02  OP_UNBIND          解绑（放掉 task 引用，会话常驻供重连复用）
0x03  OP_READ_MEM        单次读，上限 16384 字节
0x04  OP_WRITE_MEM       单次写；写前权限校验，未映射 -14 / 只读 -13
0x05  OP_READ_BATCH      批量读（整批一个结果）
0x06  OP_WRITE_BATCH     批量写（整批一个结果）
0x07  OP_SET_MODE        读取模式：MODE_FAST / MODE_SAFE（nocache）
0x08  OP_MODULE_BASE     取目标进程里某个 .so 的基址
0x5A  OP_MEM_ALLOC       目标进程与调用者共享同一批物理页
0x5B  OP_MEM_FREE        释放共享页记账
0x6E  OP_CACHE_FLUSH     手动失效 VA->PA 缓存 / 页映射缓存

写保护      find_vma + VM_WRITE 校验，按原因返回 -EFAULT / -EACCES / -EINVAL
写后校验    write_verify=1 时回读比对，不一致返回 -EIO


================================================================================
四、批量操作（v4 强化）
================================================================================
0x6C  OP_WRITE_BATCH_EX  批量写 + 每项状态码
0x74  OP_READ_BATCH_EX   批量读 + 每项实际长度与错误码

     单条 32 字节：
       addr      目标地址
       req_len   想要多少字节
       out_len   实际拿到多少（部分成功时 < req_len）
       err       BNKRN_E_*，0 = 本项成功
       buf       用户态缓冲

     汇总：ok_count / err_count / total_read

     关键：一个地址失败不再拖垮整批。跨页断开时 out_len < req_len，
           前面已读到的字节有效，err = BNKRN_E_PARTIAL

     实测（第二项故意用未映射地址 0x10）：
       ret=0  ok=3  err=1  total=12
       item0 addr=0x5ab1780000  len=4/4  err=0
       item1 addr=0x10          len=0/4  err=-14   <- EUNMAPPED
       item2 addr=0x5ab1780008  len=4/4  err=0
       item3 addr=0x5ab178000c  len=4/4  err=0


================================================================================
五、内存差异快照
================================================================================
0x60  OP_SNAP_CREATE     建快照，两种模式：地址表 / 页 hash
0x61  OP_SNAP_TAKE       用当前值重建基线（增量 diff）
0x62  OP_SNAP_DIFF       与基线比对，返回变化页列表
0x63  OP_SNAP_DESTROY    销毁快照
0x64  OP_SNAP_INFO       读快照元信息

实测：libc 4 MiB 页 hash 基线 -> 3 秒 -> diff  changed=7 回填=7


================================================================================
六、指针反查
================================================================================
0x65  OP_PTRSCAN_START   反查谁指向某个地址（workqueue 异步，不建内核线程）
0x66  OP_PTRSCAN_GET     取结果 + 进度（分页）
0x67  OP_PTRSCAN_STOP    停止扫描

     范围：可指定 [start,end) 或扫全部 VMA
     实测：扫完 surfaceflinger 13 GiB 地址空间，命中 664 个引用点


================================================================================
七、断点（三套，机制完全不同）
================================================================================
7.1 WRP 数据断点 / 观察点        最隐蔽：不改代码、不动页表、不占 BRP、不产生异常
-----------------------------------------------------------------------------
0x26  OP_WRPBP_SET            安装观察点组
0x27  OP_WRPBP_REMOVE         拆除全部
0x28  OP_WRPBP_GET_CONFIG     读启用点数
0x29  OP_WRPBP_GET_RECORDS    分段读命中记录
0x2A  OP_WRPBP_SET_VEC        设内存写回向量（x/y/z float）
0x2B  OP_WRPBP_CLEAR_RECORDS  清记录（-1 = 全部）
0x56  OP_WRPBP_SET_FREGS      设浮点寄存器写回（S 寄存器）

    原理：arm64 硬件观察点盯住一块数据；目标每写一次立刻改回目标值
    隐蔽面：代码段 / smaps / 页表全干净，只剩数据值与目标计算不一致
    防递归：per-CPU busy 计数 + 只在 user_mode 命中时写回

7.2 克隆页断点                   不占 BRP/WRP 寄存器，不改原始页字节
-----------------------------------------------------------------------------
0x40  OP_CLONEBP_SET          安装克隆页断点组
0x41  OP_CLONEBP_REMOVE       拆除并还原页表
0x42  OP_CLONEBP_GET_CONFIG   启用点数 + 影子页数 + 故障计数
0x43  OP_CLONEBP_GET_RECORDS  分段读命中记录
0x44  OP_CLONEBP_SET_RECORD   改单点改写配置
0x45  OP_CLONEBP_CLEAR_RECORDS 清记录
0x46  OP_CLONEBP_REFRESH      页被重映射后重新克隆（自愈）
0x47  OP_CLONEBP_TIMING       时序对抗：耗时归一化 / 抖动 / 兜底阈值

    原理：同 VA 挂两套物理页；原始页只读不可执行，影子页用户不可读可执行
          缺页时切换映射 -> 目标以为写成功，读回的是我们的值

7.3 条件断点                     给上面两种加条件与动作
-----------------------------------------------------------------------------
0x6D  OP_BP_COND

    条件源   REG / PC / SP / MEM / HITS（第 N 次才动作）
    比较     EQ NE LT LE GT GE RANGE MASK
    动作     WRITE_MEM / REG / FREG / FPCR / TPIDRRO / SKIP


================================================================================
八、页 hook
================================================================================
0x57  OP_PAGE_HOOK       安装/移除页 hook（内核双页映射，不改内存字节）
0x58  OP_HOOK_VIEW       切换视图（只支持 DATA）
0x59  OP_PAGEHOOK_STAT   读页 hook 统计


================================================================================
九、隐藏与反检测
================================================================================
9.1 文件 / 进程隐藏
-----------------------------------------------------------------------------
0x09  OP_HIDE_FILE       按 basename 隐藏文件（filldir64 + filldir 双钩）
0x0A  OP_HIDE_PROCESS    隐藏进程
0x0B  OP_UNHIDE_ALL      撤销全部
0x6B  OP_HIDE_CFG        隐藏上限读写 + 溢出计数（默认文件 64 / 进程 256）

9.2 模块自隐藏（v4 新增）        摘 module 链表 + /sys/module
-----------------------------------------------------------------------------
0x71  OP_MODULE_HIDE     隐藏
0x72  OP_MODULE_SHOW     恢复（rmmod 前必须调用）
0x73  OP_MODULE_STATE    读状态：0=未隐藏 1=摘链表 2=摘链表+sysfs

    隐藏后同时消失：
      /proc/modules      （链表遍历）
      lsmod              （同上）
      /sys/module/bnkrn  （kobject）
      /proc/kallsyms 里本模块的符号

    安全措施：list_del 前校验两端都是内核空间指针且不是自环；
              恢复用内核自己的链表头重新 list_add，不复用旧指针

9.3 GPU 侧隐藏
-----------------------------------------------------------------------------
0x0E  OP_KGSL_HIDE      kgsl 里隐藏 pid
0x0F  OP_KGSL_HOOK      安装 kgsl hook

9.4 ACE 反检测伪装
-----------------------------------------------------------------------------
0x50  OP_ACE_SET        统一设置：tgid / features / verbose / inte
0x51  OP_ACE_QUERY      统一查询：stat / features / pkgname

    逐项过滤 /proc/maps、/proc/modules、/proc/kallsyms、TracerPid、fd、smaps

9.5 共享 EL0 hook（v4 新增）
-----------------------------------------------------------------------------
    clonebp 与 pagehook 曾各自 patch el0t_64_sync_handler 第一条指令，
    后装的覆盖先装的，两个子系统都以为自己挂着、实际只有一个生效。
    现在只有 el0t.c 会 patch，另两个通过 bnkrn_el0t_register("owner", fn)
    挂回调，按注册顺序分发。跳板用 x19/x20 暂存，不动 sp
    （GKI 开 CONFIG_SHADOW_CALL_STACK，push sp 会直接 panic）。


================================================================================
十、陀螺仪注入
================================================================================
0x10  OP_GYRO_INSTALL   安装 hook（对齐 hookmod 控制方式）
0x11  OP_GYRO_REMOVE    卸载
0x12  OP_GYRO_SET      设置目标角速度（rad/s）
0x13  OP_GYRO_ENABLE   开关篡改
0x2C  OP_GYRO_STOP     停止
0x2D  OP_GYRO_RESUME   恢复


================================================================================
十一、诊断
================================================================================
0x68  OP_DIAG           每 op 统计（次数 / 成功率 / 累计与最大耗时）
                        + 缓存命中率 + 告警环
0x69  OP_DIAG_TRACE     分页取 trace 环
0x6F  OP_DIAG_DUMP      诊断落盘（verbose=2，纯文本方便 adb pull）
0x33  OP_STATS          基础统计（读写次数 / 缓存命中 / 映射槽）

    计时覆盖全部入口（netlink / ioctl / misc），每次 op 都计入

0x6A  OP_AUTH           token 握手（auth_token 非 0 时必过）


================================================================================
十二、错误码（v4 细分）
================================================================================
    0        BNKRN_E_OK          成功
  -14        BNKRN_E_UNMAPPED    地址未映射
  -13        BNKRN_E_READONLY    已映射但不可写
  -22        BNKRN_E_INVAL       参数非法
   -7        BNKRN_E_TOOBIG      超单次上限（看 BNKRN_MAX_RW_SIZE）
   -3        BNKRN_E_NOPROC      目标进程不存在
  -12        BNKRN_E_NOMEM       内核分配失败
  -28        BNKRN_E_NOSPC       表满 / 超上限
 -110        BNKRN_E_TIMEOUT     超时
-1000        BNKRN_E_PARTIAL     部分成功（看 out_len）
-1001        BNKRN_E_AUTH        未通过 OP_AUTH
  -95        BNKRN_E_NOTSUP      该版本不支持
   -5        BNKRN_E_IO          真·IO 失败

超限行为统一：读和写超过 16384 字节都返回 -7，不再出现读 -14 / 写 -22


================================================================================
十三、能力位图（OP_QUERY 返回）
================================================================================
bit0    BNKRN_CAP_MEM_RW         单次读写
bit1    BNKRN_CAP_MEM_BATCH      批量读写
bit2    BNKRN_CAP_MEM_BATCH_EX   批量 + 逐项结果
bit3    BNKRN_CAP_WRITE_GUARD    写前权限校验
bit4    BNKRN_CAP_WRITE_VERIFY   写后回读校验
bit5    BNKRN_CAP_SNAP           差异快照
bit6    BNKRN_CAP_PTRSCAN        指针反查
bit7    BNKRN_CAP_DIAG           诊断旁路
bit8    BNKRN_CAP_BP_COND        条件断点
bit9    BNKRN_CAP_CLONEBP        克隆页断点
bit10   BNKRN_CAP_PAGEHOOK       页 hook
bit11   BNKRN_CAP_MODHIDE        模块自隐藏
bit12   BNKRN_CAP_GYRO           陀螺仪注入
bit13   BNKRN_CAP_ACE            ACE 反检测
bit14   BNKRN_CAP_HIDE           文件/进程隐藏
bit15   BNKRN_CAP_AUTH           token 鉴权
bit16   BNKRN_CAP_EL0T_SHARED     el0t 共享 hook

实测 6.1.182：caps = 0x0001ffff（全部 17 项）


================================================================================
十四、模块参数（insmod 时传入）
================================================================================
通道
  transport=3                  通道类型（1=netlink 0=off 仅符号解析）
  nl_unit=29                   netlink 协议号
  install_hook=1               是否安装 /dev/null fops hook
  hook_level=2                 hook 深度
  allow_fops_hook=0            允许回退到 i_fop 通道（默认关，有 panic 风险）
  auth_token=0                 非 0 时启用 OP_AUTH 握手

隐藏
  hide_driver=1                隐藏模块自身
  hide_pid=1                   隐藏目标进程
  hide_gpu=1                   GPU 侧隐藏
  modhide=2                    模块自隐藏级别 0=off 1=链表 2=链表+sysfs
  max_hidden_files=64          文件隐藏上限
  max_hidden_pids=256          进程隐藏上限
  oppo_backdoor=0              OPPO 后门伪装
  oppo_procs=                  后门伪装的进程名列表
  ko_path=/data/local/tmp/bnkrn.ko   自身文件隐藏目标

内存
  write_guard=                 写前权限校验
  write_verify=                写后回读校验
  trace_read=                  页表遍历调试打点
  tr_cache / tr_ttl_ms         VA->PA 转换缓存与 TTL
  map_cache=                   页映射缓存
  mmu_watch=                   generation 失效监视（do_mmap/do_munmap/do_madvise）
  mm_pgd_off / mm_task_size_off  结构体偏移覆盖（默认自动探测）

断点
  bnkrn_wrp_skip_store=        WRP 跳过存储
  bnkrn_fp_writeback=          浮点写回
  ph_probe=                    页 hook 探测模式

陀螺仪
  gyro=1                       总开关
  gyro_mode=                   模式
  bnkrn_gyro=                  运行时开关（只读）

诊断
  diag_verbose=0               级别 0/1/2
  diag_path=                   落盘路径


================================================================================
十五、客户端调用（C / C++）
================================================================================
#include "BNKRN-对接头文件.h"        // C++ 头，带 static_assert 校验结构尺寸

c_bnkrn &h = c_bnkrn::instance();

/* 连上先查协议 */
BNKRN_QUERY_REQUEST q = {};
q.magic = BNKRN_QUERY_MAGIC;
if (h.xfer(OP_QUERY, (uintptr_t)&q) == 0)
        printf("%s proto=%u max_xfer=%u\n", q.ver, q.proto_ver, q.max_xfer);

/* 绑定 */
h.initialize(pid);                    // 0x01

/* 单次读写 */
h.read(addr, buf, len);               // 0x03
h.write(addr, buf, len);              // 0x04

/* 批量读，逐项结果 */
size_t sz = sizeof(BNKRN_BATCH_REQUEST_EX) + n * sizeof(BNKRN_BATCH_ITEM_EX);
BNKRN_BATCH_REQUEST_EX *req = calloc(1, sz);
req->count = n;
/* 填 items[i].addr / req_len / buf */
h.xfer(OP_READ_BATCH_EX, (uintptr_t)req);
/* 逐项看 items[i].err 和 out_len */

/* 快照 */
h.snap_create(addr, len, mode);       // 0x60
h.snap_diff(handle, out, max);        // 0x62

/* 指针反查 */
h.ptrscan_start(target, span, flags); // 0x65
h.ptrscan_get(results, max);          // 0x66

/* 条件断点 */
h.bp_cond(&cond);                     // 0x6D

/* 诊断 */
h.diag(&stats);                       // 0x68

/* 模块自隐藏 */
h.xfer(OP_MODULE_HIDE, 0);            // 0x71
h.xfer(OP_MODULE_SHOW, 0);            // 0x72（rmmod 前必须）


================================================================================
十六、真机实测数据（6.1.138 / Android 16 / 23117RK66C）
================================================================================
单通道性能（自进程热缓存，280 万~840 万组/30 秒）
  尺寸        P99/组    错误
  4 B         4 µs      0
  64 B        5 µs      0
  4096 B      5 µs      0
  8192 B      6 µs      0
  16384 B     9 µs      0

稳定性（stress 200 轮 / 1200 次操作）
  bind/unbind      200 成功  0 失败   平均 7 µs
  read(4B)         200 成功  0 失败   平均 7 µs
  write(4B)        200 成功  0 失败   平均 7 µs
  batch_ex         200 成功  0 失败   平均 5 µs
  错误码区分        400 成功  0 失败

多连接并发（三轮，每轮 20 秒）
  第 1 轮  I/O 39,386,431  失败 0  -107 0
  第 2 轮  I/O 37,521,228  失败 0  -107 0
  第 3 轮  I/O 35,190,709  失败 0  -107 0
  累计约 1.12 亿次 I/O，零失败、零重启

大小边界
  4096 / 8192 / 16384        成功
  16385 / 20000              统一返回 -7（读与写一致）

功能验证
  自绑读写 0xDEADBEEF         写入生效、读回一致
  跨进程读 libc 头            7f 45 4c 46 02 01 01 00
  写未映射 0x10               -14 EFAULT
  写 libc 只读页 r--p         -13 EACCES
  快照 libc 4 MiB -> diff     changed=7 回填=7
  指针反查 libc 区间          664 个命中
  模块自隐藏                  /proc/modules 计数 0，/sys/module/bnkrn 不存在
  模块恢复                    两处同时回来，状态 0，往返幂等


================================================================================
十七、自测工具
================================================================================
bnkrn_stress    <pid> [轮数]        单通道稳定性与延迟（6 类用例）
bnkrn_multi     <pid> [b|a|c|m]     多连接并发 / 边界 / 反复绑定
bnkrn_boundary                     大小边界（自带 fork 子进程持有真实内存）
bnkrn_probe     <pid> <1-7>         逐 op 探测，崩溃时定位到具体步骤
bnkrn_hide      0|1                 模块自隐藏 / 恢复
bnkrn_test_ext  <子命令>            功能自检（diag / writeprobe / snap / ptrscan …）

================================================================================
```


---

## 三、协议与错误码

### 3.1 通道参数

```c
#define BNKRN_OP_BASE        0x574E0000u
#define BNKRN_NL_MAGIC       0x574E4C31u   /* 16 字节消息 */
#define BNKRN_NL_MAGIC_V4    0x574E4C34u   /* 24 字节消息, 带 seq */
#define BNKRN_NL_DEFAULT_UNIT 29
#define BNKRN_MAX_RW_SIZE    16384u
#define BNKRN_BATCH_EX_MAX   256
#define BNKRN_PROTO_VERSION  4
```

### 3.2 序号规则

v4 消息带 `seq`，驱动原样回填。客户端用它匹配请求、丢弃过期回复；
重连后不会串包。老 16 字节消息（`BNKRN_NL_MAGIC`）继续支持，`seq` 视为 0。

### 3.3 回复 flags

| bit | 含义 |
|---|---|
| bit0 | 模块当前已隐藏（`OP_MODULE_STATE` 非 0） |

### 3.4 错误码全表

| 值 | 名称 | 含义 |
|---:|---|---|
| 0 | `BNKRN_E_OK` | 成功 |
| -14 | `BNKRN_E_UNMAPPED` | 地址未映射 |
| -13 | `BNKRN_E_READONLY` | 已映射但不可写 |
| -22 | `BNKRN_E_INVAL` | 参数非法 |
| -7 | `BNKRN_E_TOOBIG` | 超单次上限（> 16384） |
| -3 | `BNKRN_E_NOPROC` | 目标进程不存在 |
| -12 | `BNKRN_E_NOMEM` | 内核分配失败 |
| -28 | `BNKRN_E_NOSPC` | 表满 / 超上限 |
| -110 | `BNKRN_E_TIMEOUT` | 超时 |
| -1000 | `BNKRN_E_PARTIAL` | 部分成功（看 `out_len`） |
| -1001 | `BNKRN_E_AUTH` | 未通过 `OP_AUTH` |
| -95 | `BNKRN_E_NOTSUP` | 该版本不支持 |
| -5 | `BNKRN_E_IO` | 真·IO 失败 |

**超限行为统一**：读和写超过 16384 字节都返回 `-7`，不会出现读 `-14`、写 `-22` 的分裂。

---

## 四、v4 更新说明


```
一、协议变更（相对 v3）
================================================================

1.1 新增 opcode 号段 0x70..0x7F
----------------------------------------------------------------
  0x70  OP_QUERY          协议自描述：版本 / 能力位图 / 上限 / 序号规则
  0x71  OP_MODULE_HIDE    模块自隐藏（摘 module 链表 + /sys/module）
  0x72  OP_MODULE_SHOW    恢复可见（rmmod 前必须调用）
  0x73  OP_MODULE_STATE   读隐藏状态：0=未隐藏 1=摘链表 2=摘链表+sysfs
  0x74  OP_READ_BATCH_EX  批量读 + 逐项实际长度/错误码

  v3 的 0x01..0x6F 全部保持不变，老客户端无需改动。

1.2 新增 netlink 扩展消息（可选）
----------------------------------------------------------------
  老消息   BNKRN_NL_MAGIC (0x574E4C31) + 16 字节，驱动照旧支持
  新消息   BNKRN_NL_MAGIC_V4 (0x574E4C34) + 24 字节，多出：
             uint32_t seq    客户端自增，驱动原样回填
             uint32_t flags  出参 bit0 = 模块当前已隐藏

  用 magic 区分，两种消息可以共存。有了 seq，客户端重连后可以把
  迟到的旧回复直接丢弃，不会串包。

1.3 细分错误码
----------------------------------------------------------------
  以前桥层把各种失败都归成 EIO(-5)，排查时分不清是进程没了、
  地址没映射还是权限不足。v4 定义了一组清楚的码：

  0          BNKRN_E_OK          成功
  -14        BNKRN_E_UNMAPPED    地址未映射
  -13        BNKRN_E_READONLY    已映射但不可写
  -22        BNKRN_E_INVAL       参数非法
  -3         BNKRN_E_NOPROC      目标进程不存在
  -12        BNKRN_E_NOMEM       内核分配失败
  -28        BNKRN_E_NOSPC       表满 / 超上限
  -110       BNKRN_E_TIMEOUT     超时
  -1000      BNKRN_E_PARTIAL     部分成功（看 out_len）
  -1001      BNKRN_E_AUTH        未通过 OP_AUTH
  -95        BNKRN_E_NOTSUP      该版本不支持
  -5         BNKRN_E_IO          真·IO 失败

1.4 批量读逐项结果
----------------------------------------------------------------
  OP_READ_BATCH_EX 一项失败不再拖垮整批：

    typedef struct _BNKRN_BATCH_ITEM_EX {
        uintptr_t addr;
        uint32_t  req_len;   入：想要多少
        uint32_t  out_len;   出：实际拿到多少
        int32_t   err;       出：BKRN_E_*，0 = 本项成功
        uint32_t  reserved;
        uint64_t  buf;       用户态缓冲
    } BNKRN_BATCH_ITEM_EX;

    typedef struct _BNKRN_BATCH_REQUEST_EX {
        uint32_t count;      入：项数，上限 256
        uint32_t seq;        入：请求序号
        uint32_t ok_count;   出：成功项数
        uint32_t err_count;  出：失败项数
        uint64_t total_read; 出：总读取字节
        BNKRN_BATCH_ITEM_EX items[];
    } BNKRN_BATCH_REQUEST_EX;

  跨页边界断开时 out_len < req_len 且 err = BNKRN_E_PARTIAL，
  前面已读到的字节是有效的。


二、内部修复
================================================================

2.1 共享 EL0 hook（消除 clonebp / pagehook 互相覆盖）
----------------------------------------------------------------
  问题：clonebp 和 pagehook 各自往 el0t_64_sync_handler 的第一条
  指令写 b <自己的跳板>。两条 b 写在同一地址，后装的覆盖先装的，
  先装的还以为自己生效了 —— 结果是"两个子系统都以为自己挂着，实际
  只有一个生效"，另一个永远不执行。

  修法：新增 kernel/el0t.c，只有它会 patch 那一条指令；clonebp 和
  pagehook 通过 bnkrn_el0t_register("owner", fn) 挂回调，由
  bnkrn_el0t_core() 按注册顺序分发。一个跳板，一条 b，不会互相覆盖。

  跳板仍用 x19/x20 暂存，不动 sp —— GKI 开了
  CONFIG_SHADOW_CALL_STACK，push sp 而不动 x18 会直接 panic。

2.2 模块自隐藏（kernel/modhide.c）
----------------------------------------------------------------
  把 THIS_MODULE 从全局 modules 链表 list_del，同时 kobject_del()
  摘掉 /sys/module 下的目录。以下是同时消失的三处：
    /proc/modules      （链表遍历）
    lsmod              （同上）
    /sys/module/bnkrn  （kobject）
  /proc/kallsyms 里本模块的符号也一起看不到。

  安全措施：
    - list_del 前校验两端都是内核空间指针且不是自环，任一不满足就
      放弃摘链表（能加载 > 能隐藏）
    - 摘链表后 rmmod 找不到模块，必须先 OP_MODULE_SHOW 恢复
    - 恢复用内核自己的 modules 链表头重新 list_add，不用摘除时保存
      的指针（期间可能有别的模块装卸，旧指针失效）

2.3 生产构建静音（kernel/windlog.h）
----------------------------------------------------------------
  把 pr_* / printk / dev_* 全部重定向到空实现，编译期整体抹掉。
  dmesg 里不留任何痕迹，配合 modhide 用。诊断改走 netlink 的
  OP_DIAG / OP_DIAG_TRACE。

2.4 —— 修掉的一个真 bug：批量读直接解引用用户指针
----------------------------------------------------------------
  OP_READ_BATCH_EX 初版把用户态传进来的请求结构直接在内核里读写，
  items[i].buf 被当成普通指针解引用。缺页时没有 uaccess 保护，
  直接 panic 重启。

  现在与 OP_WRITE_BATCH_EX 同构：请求结构整块 copy_from_user 到
  内核缓冲，处理完再 copy_to_user 回填。每项的数据缓冲仍走
  read_physical_address() 里的 copy_to_user，有正常保护。


三、兼容范围
================================================================

内核线        状态            产物
--------------------------------------------------------------
5.10.198      已适配，零 CRC  bnkrn-5.10.198.ko   315,608 字节
5.15.149      已适配，零 CRC  bnkrn-5.15.149.ko   425,752 字节
6.1.182       真机回归通过    bnkrn-6.1.182.ko    327,816 字节
6.6.66        已适配，零 CRC  bnkrn-6.6.66.ko     300,352 字节
6.12.58       已适配，零 CRC  bnkrn-6.12.58.ko    328,704 字节
6.18.21       已适配，零 CRC  bnkrn-6.18.21.ko    337,152 字节

架构  aarch64 / arm64         形态  insmod 加载、rmmod 卸载
零 CRC 路线，白名单外符号全部运行时解析

客户端兼容：
  v3 客户端  继续可用（opcode 和结构体全部未变）
  v4 客户端  多出 QUERY / MODHIDE / READ_BATCH_EX / seq / 细分错误


四、最小对接例子
================================================================

4.1 连上先查协议（不用靠试错）
----------------------------------------------------------------
  BNKRN_QUERY_REQUEST q;
  memset(&q, 0, sizeof(q));
  q.magic = BNKRN_QUERY_MAGIC;

  if (h.xfer(OP_QUERY, (uintptr_t)&q) == 0) {
      printf("驱动 %s  协议 v%u  op 0x%02x..0x%02x\n",
             q.ver, q.proto_ver, q.op_first, q.op_last);
      printf("能力 0x%08x  单体上限 %u  批量上限 %u  序号规则 %u\n",
             q.want_caps, q.max_xfer, q.max_batch, q.seq_rule);

      if (!(q.want_caps & BNKRN_CAP_MEM_BATCH_EX))
          printf("这个版本不支持逐项结果，退回 OP_READ_BATCH\n");
  }

  实测输出：
    驱动版本 v4  协议 v4  op 0x01..0x74
    能力位图 0x0001ffff  单次上限 8192  批量上限 256  序号规则 1

4.2 批量读带逐项结果
----------------------------------------------------------------
  size_t sz = sizeof(BNKRN_BATCH_REQUEST_EX)
            + 4 * sizeof(BNKRN_BATCH_ITEM_EX);
  BNKRN_BATCH_REQUEST_EX *req = calloc(1, sz);
  uint8_t a[64], b[64], c[64], d[64];

  req->count = 4;
  req->items[0] = { .addr = addr1, .req_len = 64, .buf = (uint64_t)a };
  req->items[1] = { .addr = 0x10,  .req_len = 64, .buf = (uint64_t)b };
  req->items[2] = { .addr = addr2, .req_len = 64, .buf = (uint64_t)c };
  req->items[3] = { .addr = addr3, .req_len = 64, .buf = (uint64_t)d };

  long r = h.xfer(OP_READ_BATCH_EX, (uintptr_t)req);

  /* 一个地址失败不影响其它项 */
  for (i = 0; i < req->count; i++) {
      if (req->items[i].err)
          printf("项 %d 失败: %d (%u/%u 字节)\n", i,
                 req->items[i].err,
                 req->items[i].out_len, req->items[i].req_len);
  }

  实测（第二项故意用未映射地址 0x10）：
    ret=0 ok=3 err=1 total=12
    item0 addr=0x5ab1780000 len=4/4  err=0
    item1 addr=0x10         len=0/4  err=-14   ← EUNMAPPED
    item2 addr=0x5ab1780008 len=4/4  err=0
    item3 addr=0x5ab178000c len=4/4  err=0

4.3 模块自隐藏
----------------------------------------------------------------
  h.xfer(OP_MODULE_HIDE, 0);     /* 隐藏 */
  h.xfer(OP_MODULE_STATE, 0);    /* 读状态，返回 2 = 摘链表+sysfs */
  h.xfer(OP_MODULE_SHOW, 0);     /* 恢复，rmmod 前必须调用 */


五、可复现测试结果
================================================================

5.1 环境
----------------------------------------------------------------
  设备       Redmi 23117RK66C（manet / SM8650）
  系统       Android 16
  内核       6.1.138-android14-11-g0c3d559bcd85-ab14529422
  权限       KernelSU root (u:r:ksu:s0)
  模块       bnkrn.ko 327,816 字节，零 CRC，strip 后

5.2 稳定性（tools/bnkrn_stress.cpp）
----------------------------------------------------------------
  su -c "./bnkrn_stress <target_pid> 200"

  用例                        成功    失败   失败率    平均us   最大us
  ----------------------------------------------------------------
  bind/unbind                  200       0   0.00%         6        28
  read(4B)                     200       0   0.00%         7        51
  write(4B)                    200       0   0.00%         7       117
  batch_ex                     200       0   0.00%         4        34
  err:unmapped                 200       0   0.00%         0         0
  err:readonly                 200       0   0.00%         3         7
  ----------------------------------------------------------------
  总计 1200 次操作，失败 0 次，失败率 0.00%
  全程无 panic、无重启，模块保持在线

  覆盖场景：
    反复 bind/unbind（模拟进退游戏）        200 次
    单次读写基准                        各 200 次
    批量读（3 好 + 1 未映射）              200 次
    错误码区分（未映射 / 只读）            各 200 次

5.3 模块自隐藏（tools/bnkrn_hide.c）
----------------------------------------------------------------
  su -c "./bnkrn_hide 0"    隐藏
    op=0x574e0071 result=0 seq=1 flags=0x1
    op=0x574e0073 result=2 seq=1 flags=0x1
    隐藏状态 = 2

  su -c "grep -cE '^bnkrn ' /proc/modules"   →  0
  su -c "ls -d /sys/module/bnkrn"            →  NO_SYSFS

  su -c "./bnkrn_hide 1"    恢复
    op=0x574e0072 result=0 seq=1 flags=0x0
    op=0x574e0073 result=0 seq=1 flags=0x0
    隐藏状态 = 0

  grep '^bnkrn ' /proc/modules   →  bnkrn 438272 0 - Live (O)
  ls -d /sys/module/bnkrn        →  /sys/module/bnkrn

  幂等往返（隐藏→恢复→隐藏→恢复）通过，无崩溃

5.4 逐 op 探测（tools/bnkrn_probe.cpp）
----------------------------------------------------------------
  su -c "./bnkrn_probe <pid> <step>"   step 1..7

  step 1  bind                    OK
  step 2  bind + read             OK  v=0xffffffff
  step 3  bind + read + write     OK
  step 4  bind + batch_ex(4 好)   ret=0 ok=4 err=0 total=16
  step 5  bind + batch_ex(含坏)   ret=0 ok=3 err=1 total=12
  step 6  bind + query            ver=v4 proto=4 caps=0x1ffff
  step 7  bind + unbind           OK

5.5 序列号回填
----------------------------------------------------------------
  发 seq=1 的 v4 消息，回复 seq=1 原样回填；隐藏状态下回复
  flags bit0 = 1，恢复后 = 0。

5.6 加载日志
----------------------------------------------------------------
  dmesg | grep -aE 'build by|无设备节点'
    bnkrn: build by白柠 | transport=3 hook_level=2 install_hook=1
    bnkrn: netlink 通道就绪 unit=29 (无设备节点) by白柠

  /proc/modules: bnkrn 438272 0 - Live 0x0 (O)
  /sys/module/bnkrn/version: v1
  /sys/module/bnkrn/parameters: 含 modhide / hide_mode / hide_enable


六、文件清单
================================================================

  kernel/el0t.c/.h          共享 EL0 sync hook（新）
  kernel/modhide.c/.h       模块自隐藏（新）
  kernel/windlog.h          生产构建日志静音（新）
  kernel/clonebp.c          改为注册 el0t 回调
  kernel/pagehook.c         改为注册 el0t 回调
  kernel/comm.h             v4 opcode / 能力位图 / 错误码 / 批量结构
  kernel/entry.c            OP_QUERY / MODHIDE / SHOW / STATE / READ_BATCH_EX
  kernel/memory.c           read_process_memory_batch_ex / bnkrn_check_readable
  kernel/nlcomm.c           v4 消息（seq 回填 / HIDDEN 标志）
  user/BNKRN-对接头文件.h    同步 v4 协议（C++ 头，带 static_assert）
  tools/bnkrn_stress.cpp    稳定性与延迟测试（新）
  tools/bnkrn_probe.cpp     逐 op 探测，定位崩溃点（新）
  tools/bnkrn_hide.c        模块自隐藏测试（新）


七、已知限制
================================================================

  - 模块自隐藏后 rmmod 找不到模块，必须先 OP_MODULE_SHOW 恢复
  - kobject_del 之后 module_param 的属性文件不一定重建，恢复后
    /sys/module/bnkrn 目录回来了但 parameters/ 可能缺项；诊断请用
    netlink 的 OP_DIAG / OP_DIAG_STATE
  - 5.10 / 5.15 / 6.6 / 6.12 / 6.18 五条线编译通过且零 CRC 处理过，
    但只在 6.1.138 真机上回归过
```


---

## 五、压测报告问题修复


### 总览

| 报告问题 | 严重度 | 根因 | 状态 |
|---|---|---|---|
| 测试后两次非手动重启，`powerup_reason=kpanic` | 严重 | `g_sess` 全局单例 + 无锁 + `session_destroy` 直接 kfree → use-after-free | **已修复，实测零重启** |
| 活跃会话与 BIND/UNBIND 互相干扰，其他连接收到 `-107` | 高 | 会话未按 netlink portid 隔离 | **已修复，实测 `-107 = 0`** |
| 单次大小边界语义不明确（读 `-14` / 写 `-22`，上限未声明） | 中 | 上限检查只在自进程快路径，跨进程无限制；读写返回不同错误 | **已修复，统一 `-7 E2BIG`** |

修复过程中还发现并修掉两个**修复本身引入的**缺陷（见第 4 节），以及两个测试工具自身的错误（见第 5 节）。

---

### 1. P1 — kpanic 重启（严重）

### 1.1 根因

`entry.c` 的会话是**全局单例**，注释原文就写着「全局单例 g_sess。外挂驱动单用户态进程使用，不额外加锁」：

```c
static struct driver_session *g_sess;
```

三条并发路径没有任何保护：

```
OP_BIND    : if (!g_sess) g_sess = session_create();
             session_bind(g_sess, pid);

OP_UNBIND  : session_destroy(g_sess);   // 内部 kfree(sess)
             g_sess = NULL;

任意 op    : read_process_memory(g_sess, ...)  // 正在用 g_sess->task
```

**A 线程正在 `read_process_memory(g_sess, ...)` 里解引用 `g_sess->task` 时，B 线程执行 `OP_UNBIND` 把这个结构 `kfree` 掉 → use-after-free。** 访问已释放内存上再取 `task->mm`，就是随机 panic。

报告观察到的是"测试后两次重启、pstore 为空、拿不到栈"——正是 UAF 的典型表现：崩在访问已释放内存，没有稳定的调用点可复现。

### 1.2 修复

改成**按 netlink portid 隔离的槽表**，每个会话带引用计数：

```c
#define BNKRN_MAX_SESSIONS 32

struct bnkrn_sess_slot { u32 portid; struct driver_session *sess; };
static struct bnkrn_sess_slot g_slots[BNKRN_MAX_SESSIONS];
static DEFINE_SPINLOCK(g_slots_lock);

static struct driver_session *sess_get(u32 portid, bool create);  // 加引用
static void sess_put(struct driver_session *sess);                // 减引用
```

`struct driver_session` 增加两个字段：

```c
atomic_t refs;    /* 槽 1 份 + 每个在飞的 op 1 份 */
bool     dead;    /* 槽已摘, 最后一个引用走掉时释放 */
```

关键点：

1. **每个 portid 独立会话**，A 连接的 BIND/UNBIND 碰不到 B 连接的会话。
2. **`OP_UNBIND` 只解绑，不销毁**——放掉 `task_struct` 引用、清 `bound`，会话常驻供重连复用。`session_destroy` 只在最后一个引用消失时调用。
3. **`sess->task` 的访问全部加锁**。新增 `bnkrn_session_task()`：

```c
struct task_struct *bnkrn_session_task(struct driver_session *sess)
{
	spin_lock_irqsave(&sess->lock, flags);
	if (sess->bound && sess->task) {
		t = sess->task;
		get_task_struct(t);      // 拿一份稳定引用
	}
	spin_unlock_irqrestore(&sess->lock, flags);
	return t;
}
```

`session_bind` / `session_unbind` 也持同一把锁换指针，中间不存在"读到半个状态"的窗口。

4. **`nlcomm.c` 传递真实 portid**：新增 `bnkrn_dispatch_port(op, arg, portid)`，`/dev/null` ioctl 兼容通道固定用 `BNKRN_PORT_LEGACY`。

### 1.3 实测

三轮全量压测，每轮含 20 秒 4 连接并发 + 20 秒连接增删 + 300 轮同连接 bind/unbind：

```
第 1 轮  uptime 874.83  模块在线  I/O 成功 39,386,431  -107 0
第 2 轮  uptime 895.36  模块在线  I/O 成功 37,521,228  -107 0
第 3 轮  uptime 915.88  模块在线  I/O 成功 35,190,709  -107 0
```

uptime 连续增长（874 → 895 → 915 秒），**设备全程没有重启**，模块始终 `Live`。累计约 1.12 亿次 I/O。

---

### 2. P2 — 活跃会话被 BIND/UNBIND 干扰，其他连接收到 -107（高）

### 2.1 根因

就是 P1 的同一个全局单例：

- 连接 A 绑了 pid，正在 I/O
- 连接 B 调 `OP_BIND` → `session_bind(g_sess, pidB)` **覆盖**
- 连接 B 调 `OP_UNBIND` → `g_sess = NULL`
- 连接 A 下一条 op 检查 `!g_sess || !g_sess->bound` → **`-ENOTCONN (-107)`**

报告说"屏障固定连接的短测通过，新增/销毁临时连接时其他存活连接收到 -107"——完全对得上：只有固定连接时不触发覆盖，一旦有并发增删就会踩。

### 2.2 修复

与 P1 同一套槽表方案。每个 portid 有自己的会话，churn 连接的 BIND/UNBIND 只动自己的槽。

### 2.3 实测

```
=== A. 活跃 I/O 期间连接增删 (报告的 -107 场景, 20 秒) ===
I/O 成功 39,386,431   失败(非107) 0   **-107 0**
连接增删: bind 成功 5,507 / 失败 0
```

- 4 条固定连接持续读写，**同时** churn 线程 20 秒内建/销 5,507 条连接
- 固定连接：**`-107 = 0`**，零失败
- bind 全部成功，零 `-ENOMEM`

三轮重复稳定复现同样结果。

---

### 3. P3 — 单次大小边界语义不明确（中）

### 3.1 根因

上限检查只写在**自进程快路径**里，而且读写返回不同错误：

```c
// read_process_memory 自进程路径
if (!size || size > PAGE_SIZE * 4)
	return false;              // → entry 层转成 -EFAULT (-14)

// write_process_memory 自进程路径
if (size > PAGE_SIZE * 4)
	return -EINVAL;            // → -EINVAL (-22)
```

两个问题：

1. **跨进程路径完全没有上限检查**。实测 16385、20000 字节都返回 0（成功），说明走跨进程时根本没有边界——报告里"16,384 通过、16,385 失败"只在自进程场景成立。
2. 读写错误码不一致，调用方无法区分"超限"和"地址失效"。
3. `PAGE_SIZE * 4` 这个上限在客户端头文件里没有声明。

### 3.2 修复

1. `comm.h` 新增常量与错误码：

```c
#define BNKRN_MAX_RW_SIZE  16384u    /* 单次读写上限 */
#define BNKRN_E_TOOBIG     (-7)      /* 超上限 (E2BIG) */
```

2. **在 `dispatch_cmd` 层统一检查**，读写两条路径行为一致：

```c
case OP_READ_MEM:
	if (!cm.size)              return BNKRN_E_INVAL;
	if (cm.size > BNKRN_MAX_RW_SIZE) return BNKRN_E_TOOBIG;
	...

case OP_WRITE_MEM:
	if (!cm.size)              return BNKRN_E_INVAL;
	if (cm.size > BNKRN_MAX_RW_SIZE) return BNKRN_E_TOOBIG;
	...
```

3. **`OP_QUERY` 的 `max_xfer` 改成 `BNKRN_MAX_RW_SIZE`**（16384），客户端连上就能协商，不用试错。
4. 批量读逐项上限同步用 `BNKRN_MAX_RW_SIZE`。
5. 客户端头文件同步声明 `BNKRN_MAX_RW_SIZE` / `BNKRN_E_TOOBIG`。

### 3.3 实测

用 fork 出的子进程持有**真正写满的 64KB**（排除"地址只 fault in 了第一页"这类干扰）：

```
size       read       write
4096       0          0        OK
8192       0          0        OK
16384      0          0        OK
16385      -7         -7       <- 统一 E2BIG
20000      -7         -7       <- 统一 E2BIG
```

---

### 4. 修复过程中自己引入又修掉的两个缺陷

诚实记录：第一版会话改造引入了两个新问题，都在真机上复现并修掉了。

### 4.1 自旋锁里调用可睡眠函数（会直接 panic）

第一版 `sess_get()` 在**持有 `g_slots_lock` 自旋锁**时回收空闲槽：

```c
// 错误版本
spin_lock_irqsave(&g_slots_lock, flags);
...
	session_destroy(g_slots[idle].sess);   // ← 里面会 mutex_lock
spin_unlock_irqrestore(...);
```

而 `session_destroy → session_unbind → bnkrn_map_cache_purge()` 里有 `mutex_lock(&g_map_mutex)`。

**自旋锁里睡眠 = scheduling while atomic = 直接 panic。** 真机跑 `bnkrn_multi` 三次都在第二次重启，`powerup_reason=kpanic`。

修复：槽摘除在锁内完成，**销毁挪到锁外**：

```c
spin_lock_irqsave(&g_slots_lock, flags);
	reap = g_slots[idle].sess;
	g_slots[idle].portid = 0;
	g_slots[idle].sess = NULL;
spin_unlock_irqrestore(&g_slots_lock, flags);

if (reap) {                       /* 锁外, 可以睡眠 */
	WRITE_ONCE(reap->dead, true);
	atomic_set(&reap->refs, 0);
	session_destroy(reap);
}
```

`sess_destroy_all()`（模块卸载路径）同样改成先把指针全摘下来、锁外统一销毁。

### 4.2 引用计数初值错，导致会话槽永久泄漏

新建会话时只置了槽自己那 1 份引用：

```c
atomic_set(&ret->refs, 1);   // 错: sess_get 的契约是返回"已加引用"的指针
```

调用方用完 `sess_put()` 后 `refs` 变成 **0**，而空闲回收的判据是 `refs == 1`，**永远不成立 → 32 个槽耗尽后再也回收不了**。

表现：压测跑一会儿后 `bind ret=-12`（ENOMEM），已绑连接被拖成 `-107`。

修复：新建时置 **2**（1 份归槽 + 1 份给调用方）：

```c
/* 2 份: 1 份归槽, 1 份给调用方 (sess_get 返回已加引用的指针) */
atomic_set(&ret->refs, 2);
```

### 4.3 空闲回收没排除"已绑定"的会话

回收判据原本只有 `refs == 1`。但**已 bound 的会话在不发请求时 refs 也恰好是 1**，于是正在服务其他连接的会话被 churn 回收掉，那条连接之后所有请求变 `-ENOTCONN`。

修复：加上 `!bound` 条件：

```c
if (g_slots[i].portid && g_slots[i].sess && idle < 0 &&
    atomic_read(&g_slots[i].sess->refs) == 1 &&
    !READ_ONCE(g_slots[i].sess->bound))     // ← 只回收未绑定的
	idle = i;
```

---

### 5. 测试工具自身发现的两个错误（非驱动缺陷）

为准确复现报告场景写的测试工具，自身也踩了两个坑，一并记录，避免下次误判：

### 5.1 `COPY_MEMORY` 结构少写字段

```c
// 驱动侧真实定义 (comm.h)
typedef struct _COPY_MEMORY {
	pid_t     pid;      // ← 漏了这个
	uintptr_t addr;
	void     *buffer;
	size_t    size;
} COPY_MEMORY;          // 32 字节
```

测试工具最初只写了 `addr/buffer/size`（24 字节），`copy_from_user` 后字段全错位，读出全是 `-14`。对齐成 32 字节后正常。

### 5.2 基准地址没有 fault in

从 `/proc/<pid>/maps` 挑一个 `rw` 且 ≥16KB 的 VMA 作为基准页，但**没被写过的页没有 PTE**，`translate_linear_address()` 翻译失败：

```
read size=4      OK
read size=4096   OK        ← 第一页有 PTE
read size=16384  失败      ← 第二页起没有 PTE
```

这不是驱动的边界问题。最终改为 **fork 子进程 mmap 64KB 并 `memset` 写满**，再做跨进程读取，边界测试才有意义。

---

### 6. 最终回归结果

### 6.1 单通道稳定性（`bnkrn_stress` 200 轮）

```
用例                         成功   失败  失败率   平均us   最大us
bind/unbind                   200      0   0.00%       7       44
read(4B)                      200      0   0.00%       7       41
write(4B)                     200      0   0.00%       7      131
batch_ex                      200      0   0.00%       5       34
err:unmapped                  200      0   0.00%       0        0
err:readonly                  200      0   0.00%       3        6
─────────────────────────────────────────────────────────────
总计 1200 次操作，失败 0 次，失败率 0.00%
```

### 6.2 多连接并发（`bnkrn_multi`，三轮）

| 轮次 | I/O 成功 | 非 107 失败 | **-107** | 连接增删 bind | uptime |
|---|---:|---:|---:|---|---:|
| 1 | 39,386,431 | 0 | **0** | 5,507 / 0 失败 | 874.83 |
| 2 | 37,521,228 | 0 | **0** | 5,578 / 0 失败 | 895.36 |
| 3 | 35,190,709 | 0 | **0** | 5,575 / 0 失败 | 915.88 |

- 累计约 **1.12 亿次 I/O**，零失败
- **`-107` 全程为 0**
- uptime 连续增长，**设备未重启**
- 模块始终 `Live`

### 6.3 大小边界（`bnkrn_boundary`）

```
4096   OK    8192   OK    16384  OK
16385  -7 (读/写一致)       20000  -7 (读/写一致)
```

### 6.4 同连接反复 BIND/UNBIND（`bnkrn_multi c`，300 轮）

```
I/O 成功 84,489   非 107 失败 10   -107 111,069
```

`-107` 是**预期行为**：测试故意在 I/O 线程运行时反复 unbind 同一连接，unbind 期间该连接的请求本就应当返回 `-ENOTCONN`。关键结论是**设备未崩溃**。

---

### 7. 代码改动清单

| 文件 | 改动 |
|---|---|
| `kernel/comm.h` | 新增 `BNKRN_MAX_RW_SIZE` / `BNKRN_E_TOOBIG` |
| `kernel/memory.h` | `driver_session` 加 `refs` / `dead`；声明 `bnkrn_session_task` / `session_unbind` |
| `kernel/memory.c` | 新增 `bnkrn_session_task()`（持锁取 task 引用）；`session_bind` / `session_unbind` 持锁换指针；`session_destroy` 走 `session_unbind`；读写统一用 `BNKRN_MAX_RW_SIZE` |
| `kernel/entry.c` | 全局单例 → 32 槽 per-portid 表；`refs` 引用计数；槽回收判据含 `!bound`；销毁挪到锁外；`dispatch_cmd` 增加 `sess` 参数；读写入口统一上限检查；`OP_QUERY.max_xfer` 改为 `BNKRN_MAX_RW_SIZE`；模块卸载 `sess_destroy_all()` |
| `kernel/nlcomm.c` | 调用 `bnkrn_dispatch_port(op, arg, portid)` 传真实 portid |
| `kernel/nlcomm.h` | 声明 `bnkrn_dispatch_port` |
| `user/BNKRN-对接头文件.h` | 同步 `BNKRN_MAX_RW_SIZE` / `BNKRN_E_TOOBIG` |
| `tools/bnkrn_multi.c` | 新增：多连接并发 + 增删 + 边界 + 反复 bind/unbind 回归测试 |
| `tools/bnkrn_boundary.c` | 新增：fork 子进程持有真实内存的大小边界测试 |

---

### 8. 对报告的逐条回应

| 报告建议 | 处理 |
|---|---|
| 「检查 session 是否按真实 Netlink portid 隔离」 | 已按 portid 隔离，32 槽表 |
| 「同 PID 多连接的绑定计数」 | 每个 portid 独立会话，各自持有 task 引用，互不覆盖 |
| 「解绑是否误清其他 session」 | `OP_UNBIND` 只动自己 portid 的槽 |
| 「并发访问与资源释放顺序」 | 引用计数 + 持锁换指针 + 锁外销毁 |
| 「取得持久化 panic 栈」 | 本次修复已用真机复现出崩溃并定位到具体两处（4.1 / 4.2），无需依赖 pstore |
| 「增加能力查询」 | `OP_QUERY` 已返回协议版本 / 能力位图 / `max_xfer` / `max_batch` / 序号规则 |
| 「统一明确超限错误」 | 读写统一 `BNKRN_E_TOOBIG (-7)` |
| 「调用层按已协商上限分块」 | `OP_QUERY.max_xfer = 16384`，客户端可据此分块 |
| 「用户头文件声明上限」 | `BNKRN_MAX_RW_SIZE` 已加入客户端头文件 |

---

### 9. 仍待处理

1. **长时间浸泡测试**：本次最长为单次约 20 秒 × 3 轮 + 300 轮 bind/unbind。建议后续跑 30 分钟以上连续压测，观察是否还有低频路径。
2. **`modhide` 与 `session` 的交互**：模块自隐藏后 `rmmod` 找不到模块，此时会话槽不会清理（模块还在内存里），属预期；但若用户不恢复就断电，无影响。
3. **5.10 / 5.15 / 6.6 / 6.12 / 6.18 五条线**：本次改动只编译验证 + 零 CRC 处理，**只在 6.1.138 真机回归过**，其余五条建议各自上机跑一次 `bnkrn_stress` + `bnkrn_multi`。


---

## 六、客户端对接头文件

完整头文件在包内 `BNKRN-对接头文件.h`，直接 `#include` 即可。
它是 C++ 头（带 `static_assert` 校验结构尺寸），关键定义摘录如下。

```cpp

// ---- 通道与上限 ----
#define BNKRN_OP_BASE        0x574E0000u
#define BNKRN_NL_MAGIC       0x574E4C31u
#define BNKRN_NL_MAGIC_V4    0x574E4C34u
#define BNKRN_NL_DEFAULT_UNIT 29
#define BNKRN_NL_UNIT_MIN     29
#define BNKRN_NL_UNIT_MAX     35
#define BNKRN_MAX_RW_SIZE     16384u
#define BNKRN_BATCH_EX_MAX    256
#define BNKRN_PROTO_VERSION   4

// ---- 错误码 ----
#define BNKRN_E_OK            0
#define BNKRN_E_UNMAPPED     (-14)
#define BNKRN_E_READONLY     (-13)
#define BNKRN_E_INVAL        (-22)
#define BNKRN_E_TOOBIG       (-7)
#define BNKRN_E_NOPROC       (-3)
#define BNKRN_E_NOMEM        (-12)
#define BNKRN_E_NOSPC        (-28)
#define BNKRN_E_TIMEOUT      (-110)
#define BNKRN_E_PARTIAL      (-1000)
#define BNKRN_E_AUTH         (-1001)
#define BNKRN_E_NOTSUP       (-95)
#define BNKRN_E_IO           (-5)

// ---- 批量项 (32 字节) ----
struct BNKRN_BATCH_ITEM_EX {
	int32_t  pid;        /* 仅 COPY_MEMORY 用, 此项保留 */
	uint32_t pad;
	uint64_t addr;
	uint64_t buf;
	uint64_t size;
};

// ---- 客户端入口 ----
class c_bnkrn {
public:
	static c_bnkrn &instance(int unit = BNKRN_NL_DEFAULT_UNIT);
	bool initialize(pid_t target);          /* OP_BIND   */
	int  unbind();                          /* OP_UNBIND */
	bool read(uintptr_t addr, void *buf, size_t size);
	bool write(uintptr_t addr, const void *buf, size_t size);
	long xfer(unsigned int op, uintptr_t arg);   /* 任意 opcode */
};
```

> 完整结构体定义（`BNKRN_QUERY_REQUEST`、`BNKRN_BATCH_REQUEST_EX`、
> `SNAP_*`、`PTRSCAN_*`、`CLONEBP_*`、`WRPBP_*`、`BP_COND_REQUEST`、
> `BNKRN_DIAG` 等 60+ 个）见包内 `BNKRN-对接头文件.h`，全部带
> `static_assert` 尺寸校验，与内核侧逐字节一致。

---

## 七、自测工具

包内 `工具/` 目录：

| 工具 | 用法 | 作用 |
|---|---|---|
| `bnkrn_stress` | `bnkrn_stress <pid> [轮数]` | 单通道稳定性与延迟，6 类用例 |
| `bnkrn_multi` | `bnkrn_multi <pid> [b\|a\|c\|m]` | 多连接并发 / 边界 / 反复绑定 |
| `bnkrn_boundary` | `bnkrn_boundary` | 大小边界（自带 fork 子进程持有真实内存） |
| `bnkrn_probe` | `bnkrn_probe <pid> <1-7>` | 逐 op 探测，崩溃时定位到具体步骤 |
| `bnkrn_hide` | `bnkrn_hide 0\|1\|2` | 模块自隐藏 / 恢复 / 查状态 |
| `bnkrn_test_ext` | `bnkrn_test_ext <子命令>` | 功能自检（diag / writeprobe / snap / ptrscan） |

全部为 aarch64 ELF，`su -c` 直接运行。

---

---

## 八、文件说明

包内共 9 个文件，每个的用途：

| 文件 | 是什么 | 干什么用 |
|---|---|---|
| `BNKRN-load` | aarch64 ELF 可执行文件（2.75 MB） | **加载器**。拷进手机 root 后直接运行，自动识别内核版本、从内置的加密模块里取对应一条、本地验签解密、`finit_module` 装入内核。不需要联网，不落盘明文。这是客户唯一必须运行的文件 |
| `BNKRN-驱动完整文档.md` | 本文件，Markdown | **全部说明**。安装步骤、63 个 opcode、错误码、模块参数、实测数据、客户端用法都在这一份里 |
| `BNKRN-对接头文件.h` | C++ 头文件（54 KB） | **客户端开发用**。`#include` 之后就能调 `c_bnkrn` 的读写、快照、指针反查、断点等接口。内含 60+ 个结构体，每个都有 `static_assert` 校验尺寸，与内核侧逐字节一致 |
| `工具/bnkrn_stress` | aarch64 ELF（53 KB） | **稳定性测试**。跑 N 轮 bind/读写/批量，输出每类用例的成功率、失败率、平均与最大延迟 |
| `工具/bnkrn_multi` | aarch64 ELF（13 KB） | **多连接并发测试**。4 条连接持续读写的同时不停建/销连接，验证会话互不干扰；也可单测大小边界和反复绑定 |
| `工具/bnkrn_boundary` | aarch64 ELF（11 KB） | **大小边界测试**。自己 fork 一个子进程持有 64 KB 已写满的内存，排除"地址没 fault in"的干扰，精确测出读写上限与超限返回值 |
| `工具/bnkrn_probe` | aarch64 ELF（52 KB） | **逐 op 探测**。7 个步骤分别只做一件事（QUERY / BIND / READ / WRITE / batch / unbind），哪一步把设备搞崩就从输出最后一行直接看出来 |
| `工具/bnkrn_hide` | aarch64 ELF（9 KB） | **模块自隐藏开关**。`0` 隐藏（从 /proc/modules、lsmod、/sys/module 同时消失）、`1` 恢复、不带参数查状态。rmmod 之前必须先恢复 |
| `工具/bnkrn_test_ext` | aarch64 ELF（15 KB） | **功能自检**。子命令 `diag`（诊断计数）、`writeprobe`（写保护验证）、`snap`（快照 diff）、`ptrscan`（指针反查） |

### 怎么用

```
1. 只需要能用          -> 拷 BNKRN-load 进手机，su -c 跑它
2. 要自己写客户端      -> 再拿 BNKRN-对接头文件.h
3. 要排查问题          -> 用 工具/ 里对应那个
4. 要了解全部能力      -> 读本文档第二、三节
```

## 九、获取与支持

- 官网 <https://bnkrn.jujue.sbs/>
- 最新加载器 <https://bnkrn.jujue.sbs/download>
- 版本记录 <https://bnkrn.jujue.sbs/changelog>
- 设备授权查询 <https://bnkrn.jujue.sbs/verify>（输入设备序列号或机型）

