#ifndef _COMM_H_
#define _COMM_H_

#include <linux/types.h>

/*
 * BNKRN_driver 通讯协议 v2
 * 目标: 减少 ioctl 调用次数, 支持批量读写与会话缓存, 双模式读取
 */

/* ---- 操作码 ---- */
/* 独家编码: 高 16 位 = 0x574E ("WN" = bnkrn), 低 16 位 = 序号。
 * 不用通用 0x800 系列, 避免与示例驱动 / 其它模块 opcode 撞车。 */
#define BNKRN_OP_BASE 0x574E0000

enum OPERATIONS
{
	OP_BIND         = BNKRN_OP_BASE + 0x01, /* 绑定目标 pid, 缓存 task/mm (open 后先调用一次) */
	OP_UNBIND       = BNKRN_OP_BASE + 0x02, /* 解绑并释放缓存 */
	OP_READ_MEM     = BNKRN_OP_BASE + 0x03, /* 单次读 (兼容旧协议) */
	OP_WRITE_MEM    = BNKRN_OP_BASE + 0x04, /* 单次写 (兼容旧协议) */
	OP_READ_BATCH   = BNKRN_OP_BASE + 0x05, /* 批量读, 一次 ioctl 读多个离散地址 */
	OP_WRITE_BATCH  = BNKRN_OP_BASE + 0x06, /* 批量写 */
	OP_SET_MODE     = BNKRN_OP_BASE + 0x07, /* 切换读取模式 (安全/快速) */
	OP_MODULE_BASE  = BNKRN_OP_BASE + 0x08, /* 取模块基址 */
	OP_HIDE_FILE    = BNKRN_OP_BASE + 0x09, /* 隐藏文件 (按 basename) */
	OP_HIDE_PROCESS = BNKRN_OP_BASE + 0x0A, /* 隐藏进程 */
	OP_UNHIDE_ALL   = BNKRN_OP_BASE + 0x0B, /* 撤销所有隐藏 */
	OP_KGSL_HIDE    = BNKRN_OP_BASE + 0x0E, /* kgsl 隐藏 pid */
	OP_KGSL_HOOK    = BNKRN_OP_BASE + 0x0F, /* 安装 kgsl hook */
	OP_GYRO_INSTALL = BNKRN_OP_BASE + 0x10, /* 安装陀螺仪 hook (pid, 对齐 hookmod 控制方式) */
	OP_GYRO_REMOVE  = BNKRN_OP_BASE + 0x11, /* 卸载陀螺仪 hook */
	OP_GYRO_SET     = BNKRN_OP_BASE + 0x12, /* 设置目标角速度 (rad/s) */
	OP_GYRO_ENABLE  = BNKRN_OP_BASE + 0x13, /* 开关陀螺仪篡改 */

	/* ---- WRP 数据断点追踪 (观察点 + 命中即写回 + 浮点寄存器) ----
	 * 0x26..0x2B 号段; SET_FREGS 落在 0x56 (nlcomm 上界已放宽到 0xFF)。 */
	OP_WRPBP_SET          = BNKRN_OP_BASE + 0x26, /* 安装 WRP 观察点组 */
	OP_WRPBP_REMOVE       = BNKRN_OP_BASE + 0x27, /* 拆除全部 */
	OP_WRPBP_GET_CONFIG   = BNKRN_OP_BASE + 0x28, /* 读启用点数 */
	OP_WRPBP_GET_RECORDS  = BNKRN_OP_BASE + 0x29, /* 分段读命中记录 */
	OP_WRPBP_SET_VEC      = BNKRN_OP_BASE + 0x2A, /* 设内存写回向量 (x/y/z float) */
	OP_WRPBP_CLEAR_RECORDS= BNKRN_OP_BASE + 0x2B, /* 清记录 (-1 全部) */
	OP_WRPBP_SET_FREGS    = BNKRN_OP_BASE + 0x56, /* 设浮点寄存器写回 (S 寄存器) */

	/* ---- 陀螺仪停止/恢复 (暂停/恢复篡改, 保留 hook) ---- */
	OP_GYRO_STOP         = BNKRN_OP_BASE + 0x2C,
	OP_GYRO_RESUME       = BNKRN_OP_BASE + 0x2D,

	/* ---- 读取路径统计 (页映射缓存命中率, 调优用) ---- */
	OP_STATS              = BNKRN_OP_BASE + 0x33,

	/* ---- 克隆页断点 (Clone-Page): 同 VA 双物理页, 不占 BRP/WRP 寄存器 ----
	 * 原始页只读不可执行(用户 CRC 干净), 影子页用户不可读可执行(内含 BRK)。 */
	OP_CLONEBP_SET          = BNKRN_OP_BASE + 0x40, /* 安装克隆页断点组 */
	OP_CLONEBP_REMOVE       = BNKRN_OP_BASE + 0x41, /* 拆除全部并还原页表 */
	OP_CLONEBP_GET_CONFIG   = BNKRN_OP_BASE + 0x42, /* 读启用点数 + 影子页数 + 故障计数 */
	OP_CLONEBP_GET_RECORDS  = BNKRN_OP_BASE + 0x43, /* 分段读命中记录 */
	OP_CLONEBP_SET_RECORD   = BNKRN_OP_BASE + 0x44, /* 改单点改写配置 */
	OP_CLONEBP_CLEAR_RECORDS= BNKRN_OP_BASE + 0x45, /* 清记录 (-1 全部) */
	OP_CLONEBP_REFRESH      = BNKRN_OP_BASE + 0x46, /* 重新克隆影子页(页被重映射后自愈) */
	OP_CLONEBP_TIMING       = BNKRN_OP_BASE + 0x47, /* 时序对抗: 耗时归一化/抖动/兜底阈值 */
	OP_ACE_SET              = BNKRN_OP_BASE + 0x50, /* ACE 统一设置: tgid/features/verbose/inte */
	OP_ACE_QUERY            = BNKRN_OP_BASE + 0x51, /* ACE 统一查询: stat/features/pkgname */

	/* 页级执行补丁 hook (对齐 Satan HOOK_MEMORY / SET_HOOK_VIEW) */
	OP_PAGE_HOOK            = BNKRN_OP_BASE + 0x57, /* 安装/移除页 hook */
	OP_HOOK_VIEW            = BNKRN_OP_BASE + 0x58, /* 切换视图 (只支持 DATA) */
	OP_PAGEHOOK_STAT        = BNKRN_OP_BASE + 0x59, /* 读页 hook 统计 */

	/* 跨进程共享物理页 (对齐 Satan ALLOCATE_MEMORY) */
	OP_MEM_ALLOC            = BNKRN_OP_BASE + 0x5A, /* 目标进程+调用者共享同一批物理页 */
	OP_MEM_FREE             = BNKRN_OP_BASE + 0x5B, /* 释放共享页记账 */

	/* ================================================================
	 * v3 扩展号段 0x60..0x6F (2026.11)
	 * ----------------------------------------------------------------
	 * 旧号段 (0x01..0x5B) 语义一字未改, 旧客户端不用改任何代码。
	 * 新能力: 写保护 / 诊断旁路 / 内存差异快照 / 指针反查 /
	 *         断点条件与动作 / 缓存失效 / netlink 鉴权 / 隐藏上限。
	 * ================================================================ */
	OP_SNAP_CREATE          = BNKRN_OP_BASE + 0x60, /* 建内存差异快照 (地址表 / 页 hash) */
	OP_SNAP_TAKE            = BNKRN_OP_BASE + 0x61, /* 用当前值重建基线 (增量 diff) */
	OP_SNAP_DIFF            = BNKRN_OP_BASE + 0x62, /* 与基线比对, 返回变化项 */
	OP_SNAP_DESTROY         = BNKRN_OP_BASE + 0x63, /* 销毁快照 */
	OP_SNAP_INFO            = BNKRN_OP_BASE + 0x64, /* 读快照元信息 */
	OP_PTRSCAN_START        = BNKRN_OP_BASE + 0x65, /* 反查谁指向 addr (workqueue 异步) */
	OP_PTRSCAN_GET          = BNKRN_OP_BASE + 0x66, /* 取结果 + 进度 */
	OP_PTRSCAN_STOP         = BNKRN_OP_BASE + 0x67, /* 停止扫描 */
	OP_DIAG                 = BNKRN_OP_BASE + 0x68, /* 诊断旁路: 每 op 统计 + 告警环 */
	OP_DIAG_TRACE           = BNKRN_OP_BASE + 0x69, /* 分页取 trace 环 */
	OP_AUTH                 = BNKRN_OP_BASE + 0x6A, /* token 握手 (auth_token 非 0 时必过) */
	OP_HIDE_CFG             = BNKRN_OP_BASE + 0x6B, /* 隐藏上限读写 + 溢出计数 */
	OP_WRITE_BATCH_EX       = BNKRN_OP_BASE + 0x6C, /* 批量写 + 每项状态码 */
	OP_BP_COND              = BNKRN_OP_BASE + 0x6D, /* 断点条件/动作 (wrpbp + clonebp) */
	OP_CACHE_FLUSH          = BNKRN_OP_BASE + 0x6E, /* 手动失效 VA->PA / 页映射缓存 */
	OP_DIAG_DUMP            = BNKRN_OP_BASE + 0x6F, /* 诊断落盘 (verbose=2 用) */

	/* ---- v4 号段 0x70..0x7F (2026.12) ---- */
	OP_QUERY                = BNKRN_OP_BASE + 0x70, /* 协议版本 + 能力位图 + 上限 */
	OP_MODULE_HIDE          = BNKRN_OP_BASE + 0x71, /* 模块自隐藏 (摘链表/sysfs) */
	OP_MODULE_SHOW          = BNKRN_OP_BASE + 0x72, /* 恢复可见 (rmmod 前必须) */
	OP_MODULE_STATE         = BNKRN_OP_BASE + 0x73, /* 读隐藏状态 */
	OP_READ_BATCH_EX        = BNKRN_OP_BASE + 0x74, /* 批量读 + 每项实际长度/错误 */
};

/* ---- 读取模式 ---- */
enum READ_MODE
{
	MODE_FAST = 0, /* 有缓存 (ioremap_cache): 高性能, 低发热, 但可能被 cache 侧信道检测 */
	MODE_SAFE = 1, /* 无缓存 (ioremap_nocache + flush): 防侧信道, 代价是发热/变慢 */
};

/* ---- 单次读写 (兼容旧 COPY_MEMORY 布局) ---- */
typedef struct _COPY_MEMORY
{
	pid_t pid;
	uintptr_t addr;
	void *buffer;   /* 用户态缓冲 */
	size_t size;
} COPY_MEMORY, *PCOPY_MEMORY;

/* ---- 模块基址 ---- */
typedef struct _MODULE_BASE
{
	pid_t pid;
	char *name;     /* 用户态模块名字符串指针 */
	uintptr_t base;
} MODULE_BASE, *PMODULE_BASE;

/*
 * ---- 批量读/写 ----
 * 一次 ioctl 传一个 BATCH_REQUEST 头部 + count 个 BATCH_ITEM。
 * 用户态:
 *   BATCH_ITEM items[N];
 *   for i: items[i].addr / items[i].size / items[i].buffer 指向用户态缓冲
 * 内核逐个 translate + 读/写 + copy_to/from_user。
 * 相比 N 次单点 ioctl, 省去 N-1 次 syscall 与 mm 定位。
 */
typedef struct _BATCH_ITEM
{
	uintptr_t addr;
	size_t size;
	void *buffer;   /* 用户态缓冲 */
} BATCH_ITEM, *PBATCH_ITEM;

typedef struct _BATCH_REQUEST
{
	uint32_t count;
	uint32_t reserved;
	BATCH_ITEM items[]; /* 变长数组 */
} BATCH_REQUEST, *PBATCH_REQUEST;

/* ---- 模式设置 ---- */
typedef struct _MODE_REQUEST
{
	uint32_t mode;  /* MODE_FAST / MODE_SAFE */
} MODE_REQUEST, *PMODE_REQUEST;

/* ---- 陀螺仪 ---- */
typedef struct _GYRO_REQUEST
{
	u32 rx, ry, rz;  /* 目标三轴角速度, float 位模式 (IEEE 754)。内核态禁用 FP 寄存器 */
} GYRO_REQUEST, *PGYRO_REQUEST;

/*
 * ---- mmap 映射约定 ----
 * 通过 mmap(fd, ...) 将目标进程的一段虚拟地址直接映射到用户态,
 * 之后直接指针读写, 零 ioctl 开销。
 * offset 高 32 位存 pid, 低 32 位存目标虚拟地址页对齐偏移。
 * 快速映射 (MODE_FAST) 用 remap_pfn_range + ioremap_cache 语义;
 * 安全映射 (MODE_SAFE) 用 ioremap_nocache, 避免 cache 侧信道。
 * 注意: 映射长度必须页对齐, 且目标虚拟地址必须落在已映射物理页内。
 */
#define MMAP_PID_SHIFT   32
#define MMAP_OFF_MASK    0xFFFFFFFFULL

/*
 * ---- netlink 传输 (无节点通道) ----
 * 内核注册一个私有 AF_NETLINK 协议号, 用户态 socket(AF_NETLINK, SOCK_RAW, unit)
 * 发一条 BNKRN_NL_MSG, 内核在同一发送进程上下文里执行操作并回一条同样结构。
 * arg 是用户态指针, 语义与 ioctl 的 arg 完全一致, 因此 dispatch 逻辑不用改。
 * 不建任何设备节点, 不 hook 任何内核对象。
 */
#define BNKRN_NL_MAGIC 0x574E4C31u /* "WNL1" */

typedef struct _BNKRN_NL_MSG
{
	uint32_t magic;  /* BNKRN_NL_MAGIC */
	uint32_t op;     /* OPERATIONS 之一 */
	uint64_t arg;    /* 用户态指针, 同 ioctl 第三参数 */
	int64_t  result; /* 内核回填的返回值 */
} BNKRN_NL_MSG, *PBNKRN_NL_MSG;

/* ---- v4 扩展消息: 带序号, 驱动原样回填
 * 老客户端发 BNKRN_NL_MAGIC + 16 字节 BNKRN_NL_MSG, 驱动照旧支持;
 * 新客户端发 BNKRN_NL_MAGIC_V4 + 24 字节, 多出 seq / flags。
 * 客户端用 seq 匹配请求, 迟到的旧回复直接丢弃 —— 重连后不会串包。 */
#define BNKRN_NL_MAX_XFER     8192u   /* 单次 netlink 载荷上限 (字节) */
#define BNKRN_NL_MAGIC_V4     0x574E4C34u /* "WNL4" */

#define BNKRN_NL_FLAG_HIDDEN  1u          /* 出参: 模块当前已隐藏 */

typedef struct _BNKRN_NL_MSG_V4
{
	uint32_t magic;   /* BNKRN_NL_MAGIC_V4 */
	uint32_t op;
	uint64_t arg;
	int64_t  result;  /* 出参 */
	uint32_t seq;     /* 入: 客户端自增; 出: 原样回填 */
	uint32_t flags;   /* 入: 保留; 出: BNKRN_NL_FLAG_HIDDEN */
} BNKRN_NL_MSG_V4, *PBNKRN_NL_MSG_V4;


/* ---- 克隆页断点协议 ---- */
#define CLONEBP_MAX_POINTS   32
#define CLONEBP_RECORD_MAX   256

/* ---- 克隆页时序对抗配置 (读写同一结构: 写入 mode/target/jitter/bailout, 回读统计) ---- */
typedef struct _CLONEBP_TIMING_CONFIG
{
	uint32_t mode;          /* bit0=BALANCE bit1=JITTER; 0xFFFFFFFF 表示只读 */
	uint32_t target_ns;     /* BALANCE 目标单次异常耗时 (ns), 上限 200000 */
	uint32_t jitter_ns;     /* JITTER 均匀抖动上限 (ns) */
	uint32_t bailout_max;   /* 同页连续异常达到该次数就放宽为静默页 (1~4096) */
	uint64_t cost_ns;       /* 出参: 累计异常处理耗时 */
	uint64_t pad_ns;        /* 出参: 累计补齐耗时 */
	uint64_t evt_cnt;       /* 出参: 累计异常事件数 */
	uint32_t reserved[2];
} CLONEBP_TIMING_CONFIG, *PCLONEBP_TIMING_CONFIG;

#define CLONEBP_MAX_PAGES    64
#define CLONEBP_PATCH_MAX    16
#define CLONEBP_REG_MAX      8
#define CLONEBP_FREG_MAX     8
#define CLONEBP_BRK_IMM_BASE 0x1000

/* 浮点寄存器写回宽度 (freg_width) */
#define FREG_WIDTH_S  0   /* S<n> 32bit  (vregs[n] 低 32 位, 默认) */
#define FREG_WIDTH_D  1   /* D<n> 64bit  (vregs[n] 全 64 位) */
#define FREG_WIDTH_Q  2   /* Q<n> 128bit (vregs[n] 全 128 位) */

#define CLONEBP_MODE_LOG     0
#define CLONEBP_MODE_REWRITE 1

#define CLONEBP_F_ONESHOT    0x1
#define CLONEBP_F_KEEP_ORIG  0x2
#define CLONEBP_F_NO_FLUSH   0x4

enum CLONEBP_STAT_IDX
{
	CLONEBP_ST_IFAULT_IN = 0,  /* 执行命中原始页 -> 切影子 */
	CLONEBP_ST_DFAULT_IN = 1,  /* 读取命中影子页 -> 切原始 */
	CLONEBP_ST_BRK_HIT   = 2,  /* 影子页 BRK 命中 */
	CLONEBP_ST_TLB_FLUSH = 3,
	CLONEBP_ST_CLONE_OK  = 4,
	CLONEBP_ST_CLONE_FAIL= 5,
	CLONEBP_ST_MAX       = 6,
};

typedef struct _CLONEBP_POINT_CONFIG
{
	uint64_t addr;                    /* 目标函数入口 VA */
	uint32_t mode;                    /* CLONEBP_MODE_* */
	uint32_t reg_base;                /* 写回起始 X 寄存器号 0..30 */
	uint32_t reg_mask;                /* bit0..bit7 对应 reg_base+0..7 */
	uint32_t flags;                   /* CLONEBP_F_* */
	uint64_t reg_val[CLONEBP_REG_MAX];/* 写回值 */
	uint32_t imm;                     /* BRK 立即数, 0=自动分配 */
	uint32_t patch_len;               /* 影子页补丁长度, 0=写 BRK */
	uint8_t  patch[CLONEBP_PATCH_MAX];/* 影子页替换字节 */

	/* ---- 浮点寄存器写回 (arm64 S0..S31) ----
	 * reg_base/reg_mask/reg_val 只能写 X0..X30。要改 float 参数
	 * (比如 UE4 里通过 S0..S7 传的 FVector / 弹道参数) 就得走这里。
	 *
	 *   S3 = vregs[3] 的低 32 位, 所以 freg_base=3 就是 S3。
	 *   freg_mask bit0..bit7 -> freg_base+0 .. freg_base+7。
	 *   freg_val[k] 是 float 的位模式 (不是 double, 高位补 0)。
	 *
	 * 写 S3/S4/S5 三个 float: freg_base=3, freg_mask=0x7,
	 *   freg_val[0..2] = {x,y,z} 的位模式。
	 */
	uint32_t freg_base;               /* 起始 S 寄存器号 0..31 */
	uint32_t freg_mask;               /* bit0..bit7 对应 freg_base+0..7, 0=不写浮点 */
	uint32_t freg_val[CLONEBP_FREG_MAX]; /* float 位模式 */

	/* ---- 全宽浮点写回 (D/Q) + FPCR 隐蔽通道 ----
	 * freg_width 决定 freg 写回的位宽:
	 *   FREG_WIDTH_S(0) -> 用 freg_val[k] 写 vregs[n] 低 32 位 (S<n>), 默认
	 *   FREG_WIDTH_D(1) -> 用 freg_val64[k] 写 vregs[n] 全 64 位 (D<n>)
	 *   FREG_WIDTH_Q(2) -> 用 freg_val64[k]|freg_val64_hi[k] 写 vregs[n] 全
	 *                      128 位 (Q<n>), 低 64 在前
	 * freg_mask 仍是 bit0..bit7 -> freg_base+0..7。
	 *
	 * FPCR 通道: fpcr_mask 非 0 时, 把 fpsimd_state.fpcr 按
	 *   fpcr = (fpcr & ~fpcr_mask) | (fpcr_val & fpcr_mask)
	 * 改写。改 FPCR 不碰任何坐标值, 只动浮点计算行为(舍入/异常掩码),
	 * 是最隐蔽的一族。fpcr_mask=0 则不碰。
	 */
	uint32_t freg_width;                     /* FREG_WIDTH_* */
	uint64_t freg_val64[CLONEBP_FREG_MAX];   /* D 值 / Q 低 64 位 */
	uint64_t freg_val64_hi[CLONEBP_FREG_MAX];/* Q 高 64 位 */
	uint32_t fpcr_mask;                      /* 0=不写 FPCR */
	uint32_t fpcr_val;                       /* FPCR 目标位 */

	/* ---- TPIDRRO_EL0 隐蔽通道 (只读 TLS 寄存器) ----
	 * 只适配 TPIDRRO_EL0 (thread.tp_value2), 不碰 TPIDR_EL0:
	 * TPIDR_EL0 是 Bionic 的 TLS 基址, 改它 = 线程局部变量/errno 寻址
	 * 全崩。TPIDRRO_EL0 用户态只读, 游戏若用它存可改数据(坐标/状态指针)
	 * 才走这里。tpidrro_mask=0 则不写。
	 * 写入: new = (read_sysreg(tpidrro_el0) & ~mask) | (val & mask),
	 * 同时落盘 thread.tp_value2 保证后续调度一致。 */
	uint64_t tpidrro_val;                    /* TPIDRRO_EL0 目标位 */
	uint64_t tpidrro_mask;                   /* 0=不写 */
} CLONEBP_POINT_CONFIG, *PCLONEBP_POINT_CONFIG;

typedef struct _CLONEBP_SET_REQUEST
{
	uint32_t pid;          /* 目标进程 */
	uint32_t point_count;
	CLONEBP_POINT_CONFIG points[];
} CLONEBP_SET_REQUEST, *PCLONEBP_SET_REQUEST;

typedef struct _CLONEBP_RECORD
{
	uint64_t trigger_pc;
	uint64_t hit_addr;
	uint32_t hits;
	uint32_t reserved;
} CLONEBP_RECORD, *PCLONEBP_RECORD;

/* ---- 改单点配置 (OP_CLONEBP_SET_RECORD = 0x44) ----
 * 已经装好的点就地改寄存器写回值, 不用先拆再装。
 * point_index 是 clonebp_set 时的下标; point 里只有
 * reg_* / freg_* / mode / flags 会被采纳, addr / patch 忽略。
 */
typedef struct _CLONEBP_SET_RECORD_REQUEST
{
	uint32_t pid;                     /* 目标进程, 0 = 用已绑定的 mm */
	uint32_t point_index;             /* 第几个点 */
	CLONEBP_POINT_CONFIG point;       /* 新配置 */
} CLONEBP_SET_RECORD_REQUEST, *PCLONEBP_SET_RECORD_REQUEST;

typedef struct _CLONEBP_CONFIG
{
	uint32_t active_count;
	uint32_t shadow_pages;
	uint64_t faults_in_i;   /* 执行故障次数 */
	uint64_t faults_in_d;   /* 读取故障次数 */
	uint64_t brk_hits;
	uint64_t tlb_flushes;
	uint64_t clone_ok;
	uint64_t clone_fail;
	uint32_t reserved[2];
} CLONEBP_CONFIG, *PCLONEBP_CONFIG;

typedef struct _CLONEBP_RECORDS_REQUEST
{
	uint32_t point_index;
	uint32_t start_index;
	uint32_t capacity;
	uint32_t reserved;
	CLONEBP_RECORD *records;
	uint32_t *count_out;
} CLONEBP_RECORDS_REQUEST, *PCLONEBP_RECORDS_REQUEST;

/* ---- WRP 数据断点 (观察点写回, 不碰代码也不碰页表) ---- */
#define WRPBP_MAX_POINTS    2    /* arm64 只有 4 个硬件断点寄存器 */
#define WRPBP_RECORD_MAX    256
#define WRPBP_VEC_BYTES     12   /* x/y/z 三个 float */

#define HWBP_MASK_ALL       0x7U /* bit0=x bit1=y bit2=z */

enum BP_TYPE
{
	BP_TYPE_EXEC  = 1,
	BP_TYPE_READ  = 2,
	BP_TYPE_WRITE = 3,
	BP_TYPE_RW    = 4,
};

enum BP_LEN
{
	BP_LEN_1 = 1,
	BP_LEN_2 = 2,
	BP_LEN_4 = 4,
	BP_LEN_8 = 8,
};

typedef struct _HWBP_RECORD
{
	uint64_t trigger_pc;
	uint64_t hit_addr;
	uint32_t op_mask;   /* bit0=读 bit1=写 */
	uint32_t reserved;
} HWBP_RECORD, *PHWBP_RECORD;

typedef struct _WRPBP_POINT_CONFIG
{
	uint64_t watch_addr;   /* 弹道/朝向向量首地址 (12 字节 x/y/z) */
	uint32_t watch_len;    /* 1/2/4/8: 单个观察点覆盖字节数 */
	uint32_t type;         /* BP_TYPE_WRITE / BP_TYPE_RW */
	uint32_t components;   /* bit0=x bit1=y bit2=z */
	uint32_t freg_base;    /* 起始 S 寄存器号 0..31 */
	uint32_t freg_mask;    /* bit0..bit7 -> freg_base+0..7, 0=不写浮点 */
} WRPBP_POINT_CONFIG, *PWRPBP_POINT_CONFIG;

typedef struct _WRPBP_SET_REQUEST
{
	uint32_t pid;          /* 目标进程 */
	uint32_t point_count;
	WRPBP_POINT_CONFIG points[];
} WRPBP_SET_REQUEST, *PWRPBP_SET_REQUEST;

typedef struct _WRPBP_VEC_REQUEST
{
	int32_t  point_index;  /* -1 全部 */
	uint32_t enable;
	uint32_t x, y, z;      /* float 位模式 */
	uint32_t mask;         /* bit0=x bit1=y bit2=z, 0 视为 0x7 */
} WRPBP_VEC_REQUEST, *PWRPBP_VEC_REQUEST;

typedef struct _WRPBP_FREGS_REQUEST
{
	int32_t  point_index;  /* -1 全部 */
	uint32_t freg_base;    /* 起始 S 寄存器号 0..31 */
	uint32_t freg_mask;    /* bit0..bit7 -> freg_base+0..7 */
	uint32_t freg_width;   /* FREG_WIDTH_S/D/Q, 决定下面哪组值生效 */
	uint32_t freg_val[CLONEBP_FREG_MAX];       /* S: float 位模式 */
	uint64_t freg_val64[CLONEBP_FREG_MAX];     /* D: 值 / Q: 低 64 位 */
	uint64_t freg_val64_hi[CLONEBP_FREG_MAX];  /* Q: 高 64 位 */
	uint32_t fpcr_mask;    /* 0=不写 FPCR */
	uint32_t fpcr_val;     /* FPCR 目标位 */
	uint64_t tpidrro_val;  /* TPIDRRO_EL0 目标位 */
	uint64_t tpidrro_mask; /* 0=不写 */
} WRPBP_FREGS_REQUEST, *PWRPBP_FREGS_REQUEST;

typedef struct _WRPBP_CONFIG
{
	uint32_t active_count;
	uint32_t watch_addr_lo;
	uint32_t watch_addr_hi;
	uint32_t skipped;      /* 因卡写修复被跳过的 store 条数 */
	uint32_t writes;       /* 成功写回次数 */
	uint32_t fails;        /* 写回失败次数 */
	uint32_t reserved;
	uint32_t reserved2;
} WRPBP_CONFIG, *PWRPBP_CONFIG;

typedef struct _WRPBP_RECORDS_REQUEST
{
	uint32_t point_index;
	uint32_t start_index;
	uint32_t capacity;
	uint32_t reserved;
	HWBP_RECORD *records;
	uint32_t *count_out;
} WRPBP_RECORDS_REQUEST, *PWRPBP_RECORDS_REQUEST;

/* ---- 反 ACE 检测: 伪装命中统计 ---- */
#define ACE_F_MAPS     (1u << 0)
#define ACE_F_MODS     (1u << 1)
#define ACE_F_KSYM     (1u << 2)
#define ACE_F_TRACERP  (1u << 3)
#define ACE_F_FS       (1u << 4)
#define ACE_F_COMM     (1u << 5)
#define ACE_F_PORT     (1u << 6)
#define ACE_F_PROP     (1u << 7)   /* /dev/__properties__ 共享映射识别 */
#define ACE_F_FD       (1u << 8)   /* /proc/<pid>/fd 目录枚举阻断 */
#define ACE_F_SMAPS    (1u << 9)   /* /proc/<pid>/smaps 行级过滤 */
#define ACE_F_MASK     0x3FFu

typedef struct _ACE_STAT
{
	uint32_t tgid;
	uint32_t features;
	uint64_t maps_drop;      /* maps 被滤掉的行数 */
	uint64_t mod_drop;       /* /proc/modules 被滤掉的行数 */
	uint64_t ksym_drop;      /* kallsyms 被清空的符号数 */
	uint64_t tracerp_hide;   /* TracerPid 被清零的次数 */
	uint64_t fs_drop;        /* 路径类 syscall 被置空的次数 */
	uint64_t comm_drop;      /* 线程名被滤掉的行数 */
	uint64_t port_drop;      /* 调试端口连接被阻断的次数 */
	uint64_t smaps_drop;     /* smaps 被滤掉的 vma 段数 */
	uint64_t fd_drop;        /* /proc/<pid>/fd 枚举被阻断的次数 */
	uint64_t prop_hit;       /* 属性区共享映射被识别的次数 */
} ACE_STAT, *PACE_STAT;

/* ---- ACE 统一设置 (OP_ACE_SET): 一次下发全部可设项 ----
 * 0 表示「不变」的字段语义: tgid==0 不改, features==0xFFFFFFFF 不改,
 * verbose==2 不改, inte==2 不改。 */
typedef struct _ACE_SET_REQUEST
{
	uint32_t tgid;        /* 目标 tgid, 0=不改变 */
	uint32_t features;    /* 伪装开关位掩码, 0xFFFFFFFF=不改变 */
	uint32_t verbose;     /* 日志开关, 0/1=关/开, 2=不改变 */
	uint32_t inte;        /* inte 三节点, 0=接管重建假节点 1=只摘除, 2=不改变 */
} ACE_SET_REQUEST, *PACE_SET_REQUEST;

/* ---- ACE 统一查询 (OP_ACE_QUERY) ----
 * 按 cmd 填充对应输出区; pid 用于 PKGNAME 查询。 */
#define ACE_QUERY_STAT       1   /* 填 stat */
#define ACE_QUERY_FEATURES   2   /* 填 features */
#define ACE_QUERY_PKGNAME    3   /* 按 pid 填 pkgname */
#define ACE_QUERY_INTE       4   /* 填 inte / verbose (inte 字段语义补全, v3) */

/* inte 取值语义 (v3 补文档):
 *   0 = 接管重建假节点: remove_proc_entry 后 proc_create 假节点,
 *       read 返回 0 长度, write 假装成功 -> 模块表/systbl 检查永不真正执行
 *   1 = 只摘除: 只 remove_proc_entry, 不重建 -> 读取方看到节点不存在
 *   0xFFFFFFFF = 从未设置过 (查询时回这个值)
 * 旧文档只写「中断拦截模式」, 调用方无法判断该传 0 还是 1; 现在
 * OP_ACE_QUERY + ACE_QUERY_INTE 能读回当前真实生效值。 */
#define ACE_INTE_UNSET       0xFFFFFFFFu

#define ACE_PKGNAME_MAX      256

/* ---- 页级执行补丁 hook (OP_PAGE_HOOK) ----
 * 与 Satan satan_hook_request 字段一一对应。
 * install: 克隆目标页到影子页, 在影子页写入 patch, 原始页保持不可执行;
 *          首次取指触发 IABT, 内核切到影子页执行补丁, 用户读取时再切回。
 * remove:  拆掉该页 hook, 还原原始页。
 */
#define PAGE_HOOK_REMOVE     0U
#define PAGE_HOOK_INSTALL    1U
#define PAGE_HOOK_PATCH_MAX  256U

typedef struct _PAGE_HOOK_REQUEST
{
	int32_t  pid;           /* 目标进程 PID, 0=用已绑定会话 */
	uint32_t action;        /* PAGE_HOOK_INSTALL / PAGE_HOOK_REMOVE */
	uint64_t address;       /* 目标指令虚拟地址 */
	uint64_t patch_buffer;  /* 调用者进程中的补丁字节缓冲区 */
	uint32_t patch_size;    /* 补丁长度, 不能跨页, 上限 256 */
	uint32_t flags;         /* 必须为 0 */
} PAGE_HOOK_REQUEST, *PPAGE_HOOK_REQUEST;

/* ---- 视图切换 (OP_HOOK_VIEW) ----
 * 只提供 DATA 视图: 强制把该页切回原始页, 供外部读取补丁前字节。
 * 页面在 hook 生效期间从未提供可执行的用户视图。
 */
#define PAGE_HOOK_VIEW_DATA  0U

typedef struct _HOOK_VIEW_REQUEST
{
	int32_t  pid;
	uint32_t view;          /* 必须为 PAGE_HOOK_VIEW_DATA */
	uint64_t address;       /* 已 hook 页中的任意地址 */
} HOOK_VIEW_REQUEST, *PHOOK_VIEW_REQUEST;


typedef struct _ACE_QUERY_REQUEST
{
	uint32_t cmd;                 /* ACE_QUERY_* */
	uint32_t pid;                 /* PKGNAME 查询目标 */
	uint32_t inte;                /* QUERY_INTE 输出: 0/1/ACE_INTE_UNSET (原 reserved0) */
	uint32_t verbose;             /* QUERY_INTE 输出: 0/1 (原 reserved1) */
	ACE_STAT stat;                /* QUERY_STAT 输出 */
	uint32_t features;            /* QUERY_FEATURES 输出 */
	char     pkgname[ACE_PKGNAME_MAX]; /* QUERY_PKGNAME 输出 */
} ACE_QUERY_REQUEST, *PACE_QUERY_REQUEST;

/* ---- 页 hook 统计 (OP_PAGEHOOK_STAT) ---- */
#define PAGEHOOK_STAT_MAX_PAGES 16

typedef struct _PAGEHOOK_PAGE_INFO
{
	uint64_t va;
	uint32_t state;      /* 0=原始页 1=影子页 2=兜底 */
	uint32_t pad;
	uint64_t ifault;
	uint64_t dfault;
} PAGEHOOK_PAGE_INFO;

typedef struct _PAGEHOOK_STAT
{
	uint32_t page_cnt;
	uint32_t page_cnt_used;
	uint64_t ifault;     /* 取指异常(切影子页)次数 */
	uint64_t dfault;     /* 读取异常(切原始页)次数 */
	uint64_t switch_cnt;
	uint64_t view_orig;
	PAGEHOOK_PAGE_INFO pages[PAGEHOOK_STAT_MAX_PAGES];
} PAGEHOOK_STAT, *PPAGEHOOK_STAT;


/* ---- 跨进程共享页 (OP_MEM_ALLOC) ----
 * 字段与 Satan satan_allocate_memory_request 一一对应。
 * 驱动在目标进程和调用者进程各建一段 VMA, 两者映射同一批物理页。
 */
typedef struct _SHAREMEM_REQUEST
{
	int32_t  pid;             /* 目标进程 PID, 0=用已绑定会话 */
	uint32_t protection;      /* PROT_READ/PROT_WRITE/PROT_EXEC 组合 */
	uint64_t size;            /* 请求最小字节数, 4KB 向上对齐 */
	uint64_t target_address;  /* 输出: 目标进程 VA */
	uint64_t caller_address;  /* 输出: 调用者进程 VA */
	uint64_t allocated_size;  /* 输出: 实际映射长度 */
} SHAREMEM_REQUEST, *PSHAREMEM_REQUEST;

/* ==================================================================
 * v3 协议扩展结构 (2026.11)
 * ================================================================== */

/* ---- 写内存错误码 (OP_WRITE_MEM / OP_WRITE_BATCH / OP_WRITE_BATCH_EX) ----
 * 旧实现失败只回 -EFAULT, 调用方分不清「没映射」和「映射了但不让写」,
 * 写入假地址静默成功后目标进程崩溃 (见 DRIVER_PROMPT 6.1)。
 * 现在按原因分开返回, 并把次数累计进 OP_DIAG:
 *    0        成功
 *   -EFAULT  目标地址未映射 (find_vma 找不到, 或跨 VMA 边界)
 *   -EACCES  已映射但 VMA 没有 VM_WRITE (代码段 / 只读数据)
 *   -EINVAL  size == 0 或地址溢出
 *   -EIO     write_verify=1 时写后读回不一致
 *   -ENOTCONN 未 BIND
 * 模块参数 write_guard=0 可回退旧的「不校验」行为。 */
#define BNKRN_WRITE_OK          0
#define BNKRN_WRITE_EUNMAPPED   (-14)  /* -EFAULT */
#define BNKRN_WRITE_EREADONLY   (-13)  /* -EACCES */
#define BNKRN_WRITE_EINVAL      (-22)  /* -EINVAL */
#define BNKRN_WRITE_EIO         (-5)   /* -EIO */

/* ---- 批量写 (带每项状态, OP_WRITE_BATCH_EX) ----
 * 与 OP_WRITE_BATCH 的区别: items[] 里每项多一个 status 出参, 调用方能
 * 立刻知道「第 7 项写到只读页被拒」, 而不是只有总数。
 */
#define BNKRN_BATCH_EX_MAX_ITEMS 1024

typedef struct _BATCH_ITEM_EX
{
	uintptr_t addr;
	size_t    size;
	void     *buffer;   /* 用户态缓冲 */
	int32_t   status;   /* 出参: 0 / -errno */
	uint32_t  pad;
} BATCH_ITEM_EX, *PBATCH_ITEM_EX;

typedef struct _BATCH_EX_REQUEST
{
	uint32_t count;
	uint32_t ok_count;    /* 出参 */
	uint32_t fail_count;  /* 出参 */
	uint32_t pad;
	BATCH_ITEM_EX items[];
} BATCH_EX_REQUEST, *PBATCH_EX_REQUEST;

/* ---- 内存差异快照 (OP_SNAP_CREATE / TAKE / DIFF / DESTROY / INFO) ----
 * 目标: 把「扫全内存 -> 128 个候选 -> 人工判断」变成
 *       「候选基线 -> 触发动作 -> diff -> 个位数结果」。
 *
 * LIST     模式: 调用方给一张地址表 (u64 数组), 驱动逐项记值。
 * PAGEHASH 模式: 调用方给 [start,end), 驱动按页算 64 位 hash 记基线;
 *                diff 只回「哪页变了」, 调用方再在页内细扫。
 *
 * 单次 diff 最多回 BNKRN_SNAP_DIFF_MAX 条; 超过只回前 N 条并置 truncated,
 * changed 仍是「实际变化总数」, 不会因为截断而谎报。
 * 队列上限 BNKRN_SNAP_MAX 个快照; 句柄 0..BNKRN_SNAP_MAX-1。
 */
#define BNKRN_SNAP_MAX        8
#define BNKRN_SNAP_LIST_MAX   (1u << 20)  /* 地址表最多 1 Mi 项 (8 MiB 基线) */
#define BNKRN_SNAP_PAGE_MAX   (1u << 18)  /* 页 hash 最多 256 Ki 页 (1 GiB) */
#define BNKRN_SNAP_DIFF_MAX   8192        /* 单次 diff 回填上限 */

#define BNKRN_SNAP_MODE_LIST     0u   /* 地址表 */
#define BNKRN_SNAP_MODE_PAGEHASH 1u   /* 页 hash */

#define BNKRN_SNAP_VALUE_4   4u
#define BNKRN_SNAP_VALUE_8   8u

typedef struct _SNAP_CREATE_REQUEST
{
	uint32_t pid;          /* 0 = 用已绑定会话 */
	uint32_t mode;         /* BNKRN_SNAP_MODE_* */
	uint32_t value_size;   /* LIST: 4 / 8, 0 视为 8 */
	uint32_t pad;
	uint64_t start;        /* PAGEHASH: 起始 VA */
	uint64_t end;          /* PAGEHASH: 结束 VA (不含) */
	uint64_t addrs;        /* LIST: 用户态 u64 数组指针 */
	uint32_t addr_count;   /* LIST: 项数 */
	int32_t  handle;       /* 出参: 快照句柄, 失败时 < 0 */
	uint32_t entry_count;  /* 出参: 实际记了多少项 */
	uint32_t errors;       /* 出参: 建基线时读失败的项数 */
} SNAP_CREATE_REQUEST, *PSNAP_CREATE_REQUEST;

typedef struct _SNAP_DIFF_RECORD
{
	uint64_t addr;   /* LIST: 地址; PAGEHASH: 页基址 */
	uint64_t old;    /* 基线值 / 基线 hash */
	uint64_t new;    /* 当前值 / 当前 hash */
} SNAP_DIFF_RECORD, *PSNAP_DIFF_RECORD;

typedef struct _SNAP_DIFF_REQUEST
{
	int32_t  handle;
	uint32_t pad;
	uint64_t records;    /* 用户态 SNAP_DIFF_RECORD 数组 */
	uint32_t capacity;   /* 数组容量 (条), 上限 BNKRN_SNAP_DIFF_MAX */
	uint32_t changed;    /* 出参: 实际变化项数 */
	uint32_t count;      /* 出参: 本次回填条数 */
	uint32_t truncated;  /* 出参: 1 = 还有没回完的变化 */
} SNAP_DIFF_REQUEST, *PSNAP_DIFF_REQUEST;

typedef struct _SNAP_INFO
{
	int32_t  handle;      /* 入参 */
	uint32_t mode;
	uint32_t pid;
	uint32_t value_size;
	uint64_t start;
	uint64_t end;
	uint32_t entries;
	uint32_t capacity;
	uint32_t changed;     /* 最近一次 diff 的变化数 */
	uint32_t truncated;   /* 最近一次 diff 是否被截断 */
	uint32_t errors;      /* 累计读失败条目数 */
	uint32_t pad;
	uint64_t created_ms;
} SNAP_INFO, *PSNAP_INFO;

/* ---- 指针反查 (OP_PTRSCAN_START / GET / STOP) ----
 * 「谁指向地址 A」: 在目标进程里扫 8 字节对齐的字, 找等于 target
 * (EXACT) 或落在 [target, target+span) (RANGE) 的位置。扫的是数据不是
 * 指令, 不需要反汇编; 结果就是候选指针槽地址 (按它再读一次即可确认)。
 *
 * 扫描跑在 system_wq 的 work 上, 不新建内核线程名 (kthread 会在 ps 里
 * 多出一行特征)。START 立即返回, 用 GET 轮询进度。
 */
#define BNKRN_PTRSCAN_MAX_RESULTS 4096

#define BNKRN_PTRSCAN_F_EXACT     0x1u  /* 值 == target */
#define BNKRN_PTRSCAN_F_RANGE     0x2u  /* target <= 值 < target+span */
#define BNKRN_PTRSCAN_F_ALL_VMA   0x4u  /* 忽略 start/end, 扫全部可读 VMA */
#define BNKRN_PTRSCAN_F_RDONLY_OK 0x8u  /* 连只读 VMA 也扫 (默认只扫可读+可写) */

#define BNKRN_PTRSCAN_IDLE    0u
#define BNKRN_PTRSCAN_RUNNING 1u
#define BNKRN_PTRSCAN_DONE    2u
#define BNKRN_PTRSCAN_STOPPED 3u
#define BNKRN_PTRSCAN_ERROR   4u

typedef struct _PTRSCAN_STATUS
{
	uint32_t state;        /* BNKRN_PTRSCAN_* */
	uint32_t count;        /* 已找到结果数 */
	uint32_t max_results;
	uint32_t truncated;
	uint64_t target;
	uint64_t bytes_scanned;
	uint64_t total_bytes;
	uint64_t errors;       /* 读失败的 VMA 数 */
	int32_t  err;          /* state == ERROR 时的错误码 */
	uint32_t pad;
} PTRSCAN_STATUS, *PPTRSCAN_STATUS;

typedef struct _PTRSCAN_START_REQUEST
{
	uint32_t pid;
	uint32_t flags;        /* BNKRN_PTRSCAN_F_* */
	uint64_t target;
	uint64_t span;         /* RANGE: [target, target+span) */
	uint64_t start;        /* 限定扫描范围 (ALL_VMA 时忽略) */
	uint64_t end;
	uint32_t max_results;  /* 0 = BNKRN_PTRSCAN_MAX_RESULTS */
	uint32_t pad;
} PTRSCAN_START_REQUEST, *PPTRSCAN_START_REQUEST;

typedef struct _PTRSCAN_GET_REQUEST
{
	uint32_t start_index;
	uint32_t capacity;
	uint64_t results;      /* 用户态 u64 数组 */
	uint32_t count;        /* 出参 */
	uint32_t pad;
	PTRSCAN_STATUS status; /* 出参 */
} PTRSCAN_GET_REQUEST, *PPTRSCAN_GET_REQUEST;

/* ---- 诊断旁路 (OP_DIAG / OP_DIAG_TRACE / OP_DIAG_DUMP) ----
 * hide_driver=1 之后 dmesg 只剩加载那几条, 排错变黑盒。这里把「每类 op
 * 成功/失败次数、平均与最大耗时、缓存命中与失效次数、告警」全部走
 * netlink 回用户态: 不写 dmesg、不建 /proc 节点、不破坏隐藏。
 *
 * verbose: 0 = 只回累计计数 (trace 环不写)
 *          1 = 另记 err/告警进 trace 环 (默认)
 *          2 = 所有 op 都进 trace 环 + 允许 OP_DIAG_DUMP 落盘
 */
#define BNKRN_DIAG_VERSION   1u
#define BNKRN_DIAG_OPS       256
#define BNKRN_DIAG_WARN_MAX  32
#define BNKRN_DIAG_TAG_MAX   16
#define BNKRN_DIAG_CNT_MAX   16

/* BNKRN_DIAG.cnt[] 下标 (与 kernel/bnkrn_diag.h 的 enum bnkrn_cnt 对齐) */
#define BNKRN_CNT_WRITE_OK          0
#define BNKRN_CNT_WRITE_REJ_UNMAP   1
#define BNKRN_CNT_WRITE_REJ_RO      2
#define BNKRN_CNT_WRITE_REJ_ARG     3
#define BNKRN_CNT_WRITE_VERIFY_FAIL 4
#define BNKRN_CNT_TR_INVAL          5  /* VA->PA 缓存失效次数 */
#define BNKRN_CNT_HIDE_DROP         6  /* 隐藏超上限被丢掉的请求 */
#define BNKRN_CNT_HIDE_FAIL         7  /* kprobe 注册失败 */
#define BNKRN_CNT_MAP_EVICT         8
#define BNKRN_CNT_SNAP_CHANGED      9  /* 累计 diff 出来的变化项 */
#define BNKRN_CNT_PTR_HIT          10
#define BNKRN_CNT_BP_ACT           11  /* 断点条件命中并执行动作的次数 */
#define BNKRN_CNT_BP_SKIP          12  /* 断点条件不满足跳过动作的次数 */
#define BNKRN_CNT_AUTH_FAIL        13
#define BNKRN_CNT_PAGEHOOK_FAULT   14
#define BNKRN_CNT_RESERVED         15

typedef struct _BNKRN_DIAG_OPSTAT
{
	uint32_t op;      /* 完整 opcode (0x574E00xx) */
	uint32_t pad;
	uint64_t ok;
	uint64_t err;
	uint64_t ns_sum;  /* 累计耗时 */
	uint64_t ns_max;  /* 单次最大耗时 */
} BNKRN_DIAG_OPSTAT, *PBNKRN_DIAG_OPSTAT;

typedef struct _BNKRN_DIAG_WARN
{
	uint64_t ts_ms;   /* 距模块加载的毫秒数 */
	uint32_t code;
	uint32_t pad;
	uint64_t v1;
	char     tag[BNKRN_DIAG_TAG_MAX];
} BNKRN_DIAG_WARN, *PBNKRN_DIAG_WARN;

typedef struct _BNKRN_DIAG
{
	uint32_t version;
	uint32_t verbose;
	uint64_t uptime_ms;
	uint64_t ops_total;
	uint64_t ops_err;
	uint64_t cnt[BNKRN_DIAG_CNT_MAX];
	uint64_t tr_gen;                 /* 当前 VA->PA 缓存 generation */
	uint32_t op_count;               /* op[] 有效条目数 */
	uint32_t warn_count;
	BNKRN_DIAG_OPSTAT ops[BNKRN_DIAG_OPS];
	BNKRN_DIAG_WARN   warns[BNKRN_DIAG_WARN_MAX];
	/* 页映射缓存 / 翻译缓存命中率 (与 OP_STATS 同源, 这里合并进来看一块) */
	uint64_t map_reads;
	uint64_t map_hits;
	uint64_t map_misses;
	uint64_t map_evicts;
	uint64_t map_cached;
	uint64_t tr_hits;
	uint64_t tr_misses;
} BNKRN_DIAG, *PBNKRN_DIAG;

typedef struct _BNKRN_DIAG_REQUEST
{
	uint32_t cmd;      /* 0 = 读统计, 1 = 设 verbose */
	uint32_t verbose;  /* cmd=1 用的新值, 回填当前值 */
	BNKRN_DIAG diag;    /* cmd=0 输出 */
} BNKRN_DIAG_REQUEST, *PBNKRN_DIAG_REQUEST;

typedef struct _BNKRN_TRACE_ENTRY
{
	uint64_t ts_ns;   /* 单调时钟 (与 diag.uptime_ms 不同源, 只用于排序) */
	uint64_t a1;      /* 本次 op 的 arg (用户态指针值), 便于对齐调用日志 */
	uint32_t op;
	int32_t  ret;
} BNKRN_TRACE_ENTRY, *PBNKRN_TRACE_ENTRY;

typedef struct _BNKRN_TRACE_REQUEST
{
	uint32_t cursor;    /* 入参: 从第几条开始 (全局序号, 0 = 最早还在环里的) */
	uint32_t capacity;  /* 入参: 最多回几条 (<= 512) */
	uint32_t count;     /* 出参 */
	uint32_t dropped;   /* 出参: 已被环覆盖掉的条数 */
	uint64_t seq;       /* 出参: 下一条全局序号 (下次从这里继续) */
	uint64_t entries;   /* 用户态 BNKRN_TRACE_ENTRY 数组 */
} BNKRN_TRACE_REQUEST, *PBNKRN_TRACE_REQUEST;

/* ---- 隐藏上限 (OP_HIDE_CFG) ----
 * 原来的上限写死在 hide.c (16 文件 / 64 进程), 超了静默失败, 调用方
 * 完全不知道「这次没藏住」。现在上限可读写, 超限计数进 OP_DIAG。
 * 0 表示「本次不改」, 回填一律是当前真实值。
 */
#define BNKRN_HIDE_FILE_CAP  64
#define BNKRN_HIDE_PID_CAP   256

typedef struct _HIDE_CFG_REQUEST
{
	uint32_t max_files;  /* 入参 0=不改 / 出参 当前上限 */
	uint32_t max_pids;
	uint32_t cur_files;  /* 出参 */
	uint32_t cur_pids;
	uint32_t drops;      /* 出参: 因超上限被丢掉的请求累计 */
	uint32_t hooks;      /* 出参: 已注册的 filldir kprobe 数 */
} HIDE_CFG_REQUEST, *PHIDE_CFG_REQUEST;

/* ---- 断点条件 / 动作 (OP_BP_COND) ----
 * 解决「断点命中就改写」的两个实际问题:
 *   1) 只在下蹲/开镜等特定状态改写 -> 加条件 (寄存器/PC/命中次数/内存值)
 *   2) 命中一千次只改三次             -> 加 hit_mod
 *   3) 只想记录不想改                 -> action = 0 (只记录)
 *
 * 条件全是整数比较, 在断点上下文里完成, 不走内存分配、不睡眠。
 * SRC_MEM 走 copy_from_user_nofault (断点上下文唯一的读内存方式)。
 *
 * 注意: 条件不满足时只跳过「动作」, 命中记录照写 (记录本身是只读的,
 * 对隐蔽性没有影响)。
 */
#define BNKRN_COND_TARGET_WRPBP    0u
#define BNKRN_COND_TARGET_CLONEBP  1u

#define BNKRN_COND_SRC_REG   0u  /* X<reg> */
#define BNKRN_COND_SRC_PC    1u  /* 触发 PC */
#define BNKRN_COND_SRC_SP    2u  /* SP */
#define BNKRN_COND_SRC_HITS  3u  /* 该点累计命中次数 */
#define BNKRN_COND_SRC_MEM   4u  /* 从 addr 读 u64 (nofault) */

#define BNKRN_COND_OP_EQ     0u
#define BNKRN_COND_OP_NE     1u
#define BNKRN_COND_OP_LT     2u
#define BNKRN_COND_OP_GT     3u
#define BNKRN_COND_OP_LE     4u
#define BNKRN_COND_OP_GE     5u
#define BNKRN_COND_OP_MASK   6u  /* (v & mask) == (val & mask) */
#define BNKRN_COND_OP_RANGE  7u  /* val <= v <= val2 */

#define BNKRN_ACT_WRITE_MEM  0x01u  /* wrpbp: 写回 watch 地址的内存 */
#define BNKRN_ACT_REG        0x02u  /* x0..x28 写回 */
#define BNKRN_ACT_FREG       0x04u  /* S/D/Q 寄存器写回 */
#define BNKRN_ACT_FPCR       0x08u  /* FPCR 写回 */
#define BNKRN_ACT_TPIDRRO    0x10u  /* TPIDRRO_EL0 写回 */
#define BNKRN_ACT_SKIP       0x20u  /* wrpbp: 跳过触发的 store */
#define BNKRN_ACT_ALL        0x3Fu

typedef struct _BNKRN_BP_COND_REQUEST
{
	uint32_t target;       /* BNKRN_COND_TARGET_* */
	uint32_t point_index;  /* 0..N, 0xFFFFFFFF = 全部 */
	uint32_t enable;       /* 0 = 清掉条件 (回到无条件) */
	uint32_t hit_mod;      /* 每 N 次命中才动作, 0/1 = 每次都动作 */
	uint32_t src;          /* BNKRN_COND_SRC_* */
	uint32_t reg;          /* SRC_REG 时的 X 寄存器号 0..30 */
	uint32_t op;           /* BNKRN_COND_OP_* */
	uint32_t action;       /* BNKRN_ACT_* 组合, 0 = 全部动作 */
	uint64_t val;          /* 比较值 */
	uint64_t val2;         /* RANGE 上界 / 其他 op 忽略 */
	uint64_t mask;         /* MASK op 用 */
	uint64_t addr;         /* SRC_MEM 时的目标地址 */
} BNKRN_BP_COND_REQUEST, *PBNKRN_BP_COND_REQUEST;

/* ---- 缓存失效 (OP_CACHE_FLUSH) ----
 * flags bit0=VA->PA 翻译缓存, bit1=页映射缓存, bit2 保留。
 * 返回实际清掉的条目数 (翻译缓存是惰性失效, 这里返回 0 也正常)。
 */
#define BNKRN_FLUSH_TR   0x1u
#define BNKRN_FLUSH_MAP  0x2u

/* ---- 诊断落盘 (OP_DIAG_DUMP) ----
 * path 为空时用模块参数 diag_path (默认 /data/local/tmp/bnkrn_trace)。
 * 内容 = OP_DIAG 的快照 + trace 环, 纯文本, 方便 adb pull。
 */
#define BNKRN_DIAG_DUMP_PATH_MAX 128

typedef struct _BNKRN_DIAG_DUMP_REQUEST
{
	uint64_t path;   /* 用户态字符串指针, 0 = 用默认路径 */
	uint32_t len;    /* path 长度 (含 NUL 也可以), 上限 128 */
	uint32_t flags;  /* bit0 = 带上 trace 环 */
	uint64_t bytes;  /* 出参: 实际写入字节数 */
} BNKRN_DIAG_DUMP_REQUEST, *PBNKRN_DIAG_DUMP_REQUEST;


/* ================================================================
 * v4 号段 (2026.12): 协议自描述 / 细分错误 / 批量逐项结果
 * ================================================================ */

#define BNKRN_PROTO_VERSION   4
#define BNKRN_DRIVER_VERSION  "v4"

/* ---- 能力位图 (OP_QUERY 返回) ---- */
#define BNKRN_CAP_MEM_RW        (1u << 0)   /* 单次读写 */
#define BNKRN_CAP_MEM_BATCH     (1u << 1)   /* 批量读写 */
#define BNKRN_CAP_MEM_BATCH_EX  (1u << 2)   /* 批量 + 逐项结果 */
#define BNKRN_CAP_WRITE_GUARD   (1u << 3)   /* 写前权限校验 */
#define BNKRN_CAP_WRITE_VERIFY  (1u << 4)   /* 写后回读校验 */
#define BNKRN_CAP_SNAP          (1u << 5)   /* 差异快照 */
#define BNKRN_CAP_PTRSCAN       (1u << 6)   /* 指针反查 */
#define BNKRN_CAP_DIAG          (1u << 7)   /* 诊断旁路 */
#define BNKRN_CAP_BP_COND       (1u << 8)   /* 条件断点 */
#define BNKRN_CAP_CLONEBP       (1u << 9)   /* 克隆页断点 */
#define BNKRN_CAP_PAGEHOOK      (1u << 10)  /* 页 hook */
#define BNKRN_CAP_MODHIDE       (1u << 11)  /* 模块自隐藏 */
#define BNKRN_CAP_GYRO          (1u << 12)  /* 陀螺仪注入 */
#define BNKRN_CAP_ACE           (1u << 13)  /* ACE 反检测 */
#define BNKRN_CAP_HIDE          (1u << 14)  /* 文件/进程隐藏 */
#define BNKRN_CAP_AUTH          (1u << 15)  /* token 鉴权 */
#define BNKRN_CAP_EL0T_SHARED   (1u << 16)  /* el0t 共享 hook (多子系统不打架) */

/* ---- 细分错误码 (errno 语义, 出参统一 int32) ----
 * 目标是让桥层不用把什么都归成 EIO。 */
#define BNKRN_E_OK              0
/* 单次读写上限 (字节)。超过返回 BNKRN_E_TOOBIG, 调用方按此分块。
 * 与 OP_QUERY 的 max_xfer 一致。 */
#define BNKRN_MAX_RW_SIZE     16384u

#define BNKRN_E_UNMAPPED      (-14)  /* 地址未映射 (EFAULT) */
#define BNKRN_E_READONLY      (-13)  /* 已映射但不可写 (EACCES) */
#define BNKRN_E_INVAL         (-22)  /* 参数非法 (EINVAL) */
#define BNKRN_E_TOOBIG        (-7)   /* 超单次上限 (E2BIG) */
#define BNKRN_E_NOPROC        (-3)   /* 目标进程不存在 (ESRCH) */
#define BNKRN_E_NOMEM         (-12)  /* 内核分配失败 (ENOMEM) */
#define BNKRN_E_NOSPC         (-28)  /* 表满/超上限 (ENOSPC) */
#define BNKRN_E_TIMEOUT       (-110) /* 超时 (ETIMEDOUT) */
#define BNKRN_E_PARTIAL       (-1000) /* 部分成功: 看 out_len */
#define BNKRN_E_AUTH          (-1001) /* 未通过 OP_AUTH */
#define BNKRN_E_NOTSUP        (-95)  /* 该版本不支持 (EOPNOTSUPP) */
#define BNKRN_E_IO            (-5)   /* 真·IO 失败 (EIO) */

/* ---- OP_QUERY: 请求/应答 ---- */
#define BNKRN_QUERY_MAGIC     0xB4E0A001u

typedef struct _BNKRN_QUERY_REQUEST
{
	uint32_t magic;        /* BNKRN_QUERY_MAGIC */
	uint32_t want_caps;    /* 出参: 能力位图 */
	uint32_t proto_ver;    /* 出参: BNKRN_PROTO_VERSION */
	uint32_t op_first;     /* 出参: 最小 opcode 偏移 */
	uint32_t op_last;      /* 出参: 最大 opcode 偏移 */
	uint32_t max_xfer;     /* 出参: 单次 netlink 最大载荷字节 */
	uint32_t max_batch;    /* 出参: 批量最大项数 */
	uint32_t seq_rule;     /* 出参: 序号规则 (见 BNKRN_SEQ_*) */
	uint32_t pid_self;     /* 出参: 驱动看到的调用方 tgid */
	uint32_t flags;        /* 出参: bit0=已 AUTH  bit1=模块已隐藏 */
	char     ver[32];      /* 出参: 驱动版本字符串 */
} BNKRN_QUERY_REQUEST, *PBNKRN_QUERY_REQUEST;

/* 序号规则: 客户端自增, 驱动原样回填; 0 表示不校验 */
#define BNKRN_SEQ_NONE         0
#define BNKRN_SEQ_ECHO         1   /* 驱动回填 seq, 客户端自己比对 */

/* ---- OP_READ_BATCH_EX: 每项带实际长度与错误 ---- */
typedef struct _BNKRN_BATCH_ITEM_EX
{
	uintptr_t addr;
	uint32_t  req_len;    /* 入: 想要多少 */
	uint32_t  out_len;    /* 出: 实际拿到多少 (部分读时 < req_len) */
	int32_t   err;        /* 出: BNKRN_E_* ; 0 表示本项成功 */
	uint32_t  reserved;
	uint64_t  buf;        /* 用户态缓冲 */
} BNKRN_BATCH_ITEM_EX, *PBNKRN_BATCH_ITEM_EX;

#define BNKRN_BATCH_EX_MAX 256

typedef struct _BNKRN_BATCH_REQUEST_EX
{
	uint32_t count;       /* 入: 项数, 上限 BNKRN_BATCH_EX_MAX */
	uint32_t seq;         /* 入: 请求序号, 原样回填 */
	uint32_t ok_count;    /* 出: 成功项数 */
	uint32_t err_count;   /* 出: 失败项数 */
	uint64_t total_read;  /* 出: 总读取字节数 */
	BNKRN_BATCH_ITEM_EX items[];
} BNKRN_BATCH_REQUEST_EX, *PBNKRN_BATCH_REQUEST_EX;

/* ---- OP_MODULE_STATE 返回值 ---- */
#define BNKRN_MODHIDE_OFF      0
#define BNKRN_MODHIDE_LIST     1
#define BNKRN_MODHIDE_FULL     2
#endif /* _COMM_H_ */
