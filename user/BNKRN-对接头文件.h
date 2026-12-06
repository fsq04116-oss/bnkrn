#ifndef BNKRN_DRIVER_USER_H
#define BNKRN_DRIVER_USER_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <atomic>
#include <thread>
#include <poll.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <linux/netlink.h>

#ifndef BNKRN_NL_DEFAULT_UNIT
#define BNKRN_NL_DEFAULT_UNIT 29
#define BNKRN_NL_UNIT_MIN     29
#define BNKRN_NL_UNIT_MAX     35
#endif

#define BNKRN_OP_BASE 0x574E0000

#define BNKRN_NL_MAGIC 0x574E4C31u

#define BNKRN_OP_FIRST (BNKRN_OP_BASE + 0x01)
#define BNKRN_OP_LAST  (BNKRN_OP_BASE + 0xFF)

#define BNKRN_DEV_MISC  "/dev/bnkrnc"
#define BNKRN_DEV_NULL  "/dev/null"
#define BNKRN_DEV_LOCAL "/data/local/tmp/bnkrnc"

#define MMAP_PID_SHIFT 32
#define MMAP_OFF_MASK  0xFFFFFFFFULL

enum OPERATIONS
{
	OP_BIND          = BNKRN_OP_BASE + 0x01,
	OP_UNBIND        = BNKRN_OP_BASE + 0x02,
	OP_READ_MEM      = BNKRN_OP_BASE + 0x03,
	OP_WRITE_MEM     = BNKRN_OP_BASE + 0x04,
	OP_READ_BATCH    = BNKRN_OP_BASE + 0x05,
	OP_WRITE_BATCH   = BNKRN_OP_BASE + 0x06,
	OP_SET_MODE      = BNKRN_OP_BASE + 0x07,
	OP_MODULE_BASE   = BNKRN_OP_BASE + 0x08,
	OP_HIDE_FILE     = BNKRN_OP_BASE + 0x09,
	OP_HIDE_PROCESS  = BNKRN_OP_BASE + 0x0A,
	OP_UNHIDE_ALL    = BNKRN_OP_BASE + 0x0B,
	OP_KGSL_HIDE     = BNKRN_OP_BASE + 0x0E,
	OP_KGSL_HOOK     = BNKRN_OP_BASE + 0x0F,
	OP_GYRO_INSTALL  = BNKRN_OP_BASE + 0x10,
	OP_GYRO_REMOVE   = BNKRN_OP_BASE + 0x11,
	OP_GYRO_SET      = BNKRN_OP_BASE + 0x12,
	OP_GYRO_ENABLE   = BNKRN_OP_BASE + 0x13,

	OP_WRPBP_SET          = BNKRN_OP_BASE + 0x26,
	OP_WRPBP_REMOVE       = BNKRN_OP_BASE + 0x27,
	OP_WRPBP_GET_CONFIG   = BNKRN_OP_BASE + 0x28,
	OP_WRPBP_GET_RECORDS  = BNKRN_OP_BASE + 0x29,
	OP_WRPBP_SET_VEC      = BNKRN_OP_BASE + 0x2A,
	OP_WRPBP_CLEAR_RECORDS= BNKRN_OP_BASE + 0x2B,

	OP_GYRO_STOP   = BNKRN_OP_BASE + 0x2C,
	OP_GYRO_RESUME = BNKRN_OP_BASE + 0x2D,

	OP_STATS = BNKRN_OP_BASE + 0x33,

	OP_CLONEBP_SET          = BNKRN_OP_BASE + 0x40,
	OP_CLONEBP_REMOVE       = BNKRN_OP_BASE + 0x41,
	OP_CLONEBP_GET_CONFIG   = BNKRN_OP_BASE + 0x42,
	OP_CLONEBP_GET_RECORDS  = BNKRN_OP_BASE + 0x43,
	OP_CLONEBP_SET_RECORD   = BNKRN_OP_BASE + 0x44,
	OP_CLONEBP_CLEAR_RECORDS= BNKRN_OP_BASE + 0x45,
	OP_CLONEBP_REFRESH      = BNKRN_OP_BASE + 0x46,
	OP_CLONEBP_TIMING       = BNKRN_OP_BASE + 0x47,

	OP_ACE_SET              = BNKRN_OP_BASE + 0x50,
	OP_ACE_QUERY            = BNKRN_OP_BASE + 0x51,
	OP_WRPBP_SET_FREGS      = BNKRN_OP_BASE + 0x56,
	OP_PAGE_HOOK            = BNKRN_OP_BASE + 0x57,
	OP_HOOK_VIEW            = BNKRN_OP_BASE + 0x58,
	OP_PAGEHOOK_STAT        = BNKRN_OP_BASE + 0x59,
	OP_MEM_ALLOC            = BNKRN_OP_BASE + 0x5A,
	OP_MEM_FREE             = BNKRN_OP_BASE + 0x5B,

	/* ---- v3 扩展 (0x60..0x6F), 与 kernel/comm.h 一一对应 ---- */
	OP_SNAP_CREATE          = BNKRN_OP_BASE + 0x60,
	OP_SNAP_TAKE            = BNKRN_OP_BASE + 0x61,
	OP_SNAP_DIFF            = BNKRN_OP_BASE + 0x62,
	OP_SNAP_DESTROY         = BNKRN_OP_BASE + 0x63,
	OP_SNAP_INFO            = BNKRN_OP_BASE + 0x64,
	OP_PTRSCAN_START        = BNKRN_OP_BASE + 0x65,
	OP_PTRSCAN_GET          = BNKRN_OP_BASE + 0x66,
	OP_PTRSCAN_STOP         = BNKRN_OP_BASE + 0x67,
	OP_DIAG                 = BNKRN_OP_BASE + 0x68,
	OP_DIAG_TRACE           = BNKRN_OP_BASE + 0x69,
	OP_AUTH                 = BNKRN_OP_BASE + 0x6A,
	OP_HIDE_CFG             = BNKRN_OP_BASE + 0x6B,
	OP_WRITE_BATCH_EX       = BNKRN_OP_BASE + 0x6C,
	OP_BP_COND              = BNKRN_OP_BASE + 0x6D,
	OP_CACHE_FLUSH          = BNKRN_OP_BASE + 0x6E,
	OP_DIAG_DUMP            = BNKRN_OP_BASE + 0x6F,

	/* ---- v4 号段 0x70..0x7F ---- */
	OP_QUERY                = BNKRN_OP_BASE + 0x70,
	OP_MODULE_HIDE          = BNKRN_OP_BASE + 0x71,
	OP_MODULE_SHOW          = BNKRN_OP_BASE + 0x72,
	OP_MODULE_STATE         = BNKRN_OP_BASE + 0x73,
	OP_READ_BATCH_EX        = BNKRN_OP_BASE + 0x74,
};

enum READ_MODE
{
	MODE_FAST = 0,
	MODE_SAFE = 1,
};

typedef struct _BNKRN_NL_MSG
{
	uint32_t magic;
	uint32_t op;
	uint64_t arg;
	int64_t  result;
} BNKRN_NL_MSG, *PBNKRN_NL_MSG;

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

typedef struct _COPY_MEMORY
{
	pid_t pid;
	uintptr_t addr;
	void *buffer;
	size_t size;
} COPY_MEMORY, *PCOPY_MEMORY;

typedef struct _MODULE_BASE
{
	pid_t pid;
	char *name;
	uintptr_t base;
} MODULE_BASE, *PMODULE_BASE;

typedef struct _BATCH_ITEM
{
	uintptr_t addr;
	size_t size;
	void *buffer;
} BATCH_ITEM, *PBATCH_ITEM;

typedef struct _BATCH_REQUEST
{
	uint32_t count;
	uint32_t reserved;
	BATCH_ITEM items[];
} BATCH_REQUEST, *PBATCH_REQUEST;

typedef struct _MODE_REQUEST
{
	uint32_t mode;
} MODE_REQUEST, *PMODE_REQUEST;

typedef struct _GYRO_REQUEST
{
	uint32_t rx, ry, rz;
} GYRO_REQUEST, *PGYRO_REQUEST;

typedef struct _BNKRN_MAP_STATS
{
	uint64_t reads;
	uint64_t hits;
	uint64_t misses;
	uint64_t evicts;
	uint64_t cached;
	uint64_t tr_hits;
	uint64_t tr_misses;
} BNKRN_MAP_STATS, *PBNKRN_MAP_STATS;

#define CLONEBP_MAX_POINTS   32
#define CLONEBP_RECORD_MAX   256
#define CLONEBP_MAX_PAGES    64
#define CLONEBP_PATCH_MAX    16
#define CLONEBP_REG_MAX      8
#define CLONEBP_FREG_MAX     8
#define CLONEBP_BRK_IMM_BASE 0x1000

/* 浮点寄存器写回宽度 (freg_width) */
#define FREG_WIDTH_S  0   /* S<n> 32bit  (默认) */
#define FREG_WIDTH_D  1   /* D<n> 64bit */
#define FREG_WIDTH_Q  2   /* Q<n> 128bit */

#define CLONEBP_MODE_LOG     0
#define CLONEBP_MODE_REWRITE 1

#define CLONEBP_F_ONESHOT    0x1
#define CLONEBP_F_KEEP_ORIG  0x2
#define CLONEBP_F_NO_FLUSH   0x4

enum CLONEBP_STAT_IDX
{
	CLONEBP_ST_IFAULT_IN = 0,
	CLONEBP_ST_DFAULT_IN = 1,
	CLONEBP_ST_BRK_HIT   = 2,
	CLONEBP_ST_TLB_FLUSH = 3,
	CLONEBP_ST_CLONE_OK  = 4,
	CLONEBP_ST_CLONE_FAIL= 5,
	CLONEBP_ST_MAX       = 6,
};

typedef struct _CLONEBP_POINT_CONFIG
{
	uint64_t addr;
	uint32_t mode;
	uint32_t reg_base;
	uint32_t reg_mask;
	uint32_t flags;
	uint64_t reg_val[CLONEBP_REG_MAX];
	uint32_t imm;
	uint32_t patch_len;
	uint8_t  patch[CLONEBP_PATCH_MAX];
	uint32_t freg_base;
	uint32_t freg_mask;
	uint32_t freg_val[CLONEBP_FREG_MAX]; /* float 位模式 */
	uint32_t freg_width;                     /* FREG_WIDTH_S/D/Q */
	uint64_t freg_val64[CLONEBP_FREG_MAX];   /* D 值 / Q 低 64 位 */
	uint64_t freg_val64_hi[CLONEBP_FREG_MAX];/* Q 高 64 位 */
	uint32_t fpcr_mask;                      /* 0=不写 FPCR */
	uint32_t fpcr_val;                       /* FPCR 目标位 */
	uint64_t tpidrro_val;                    /* TPIDRRO_EL0 目标位 */
	uint64_t tpidrro_mask;                   /* 0=不写 */
} CLONEBP_POINT_CONFIG, *PCLONEBP_POINT_CONFIG;

typedef struct _CLONEBP_SET_REQUEST
{
	uint32_t pid;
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

typedef struct _CLONEBP_SET_RECORD_REQUEST
{
	uint32_t pid;
	uint32_t point_index;
	CLONEBP_POINT_CONFIG point;
} CLONEBP_SET_RECORD_REQUEST, *PCLONEBP_SET_RECORD_REQUEST;

typedef struct _CLONEBP_CONFIG
{
	uint32_t active_count;
	uint32_t shadow_pages;
	uint64_t faults_in_i;
	uint64_t faults_in_d;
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

#define WRPBP_MAX_POINTS    2
#define WRPBP_RECORD_MAX    256
#define WRPBP_VEC_BYTES     12
#define HWBP_MASK_ALL       0x7U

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
	uint32_t op_mask;
	uint32_t reserved;
} HWBP_RECORD, *PHWBP_RECORD;

typedef struct _WRPBP_POINT_CONFIG
{
	uint64_t watch_addr;
	uint32_t watch_len;
	uint32_t type;
	uint32_t components;
	uint32_t freg_base;
	uint32_t freg_mask;
} WRPBP_POINT_CONFIG, *PWRPBP_POINT_CONFIG;

typedef struct _WRPBP_SET_REQUEST
{
	uint32_t pid;
	uint32_t point_count;
	WRPBP_POINT_CONFIG points[];
} WRPBP_SET_REQUEST, *PWRPBP_SET_REQUEST;

typedef struct _WRPBP_VEC_REQUEST
{
	int32_t  point_index;
	uint32_t enable;
	uint32_t x, y, z;
	uint32_t mask;
} WRPBP_VEC_REQUEST, *PWRPBP_VEC_REQUEST;

typedef struct _WRPBP_FREGS_REQUEST
{
	int32_t  point_index;
	uint32_t freg_base;
	uint32_t freg_mask;
	uint32_t freg_width;   /* FREG_WIDTH_S/D/Q */
	uint32_t freg_val[CLONEBP_FREG_MAX];
	uint64_t freg_val64[CLONEBP_FREG_MAX];
	uint64_t freg_val64_hi[CLONEBP_FREG_MAX];
	uint32_t fpcr_mask;
	uint32_t fpcr_val;
	uint64_t tpidrro_val;
	uint64_t tpidrro_mask;
} WRPBP_FREGS_REQUEST, *PWRPBP_FREGS_REQUEST;

typedef struct _WRPBP_CONFIG
{
	uint32_t active_count;
	uint32_t watch_addr_lo;
	uint32_t watch_addr_hi;
	uint32_t skipped;
	uint32_t writes;
	uint32_t fails;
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

#define CLONEBP_TIMING_BALANCE  (1u << 0)
#define CLONEBP_TIMING_JITTER   (1u << 1)
#define CLONEBP_TIMING_TARGET_MAX 200000u
#define CLONEBP_TIMING_BAILOUT_MIN 1u
#define CLONEBP_TIMING_BAILOUT_MAX 4096u

typedef struct _CLONEBP_TIMING_CONFIG
{
	uint32_t mode;
	uint32_t target_ns;
	uint32_t jitter_ns;
	uint32_t bailout_max;
	uint64_t cost_ns;
	uint64_t pad_ns;
	uint64_t evt_cnt;
	uint32_t reserved[2];
} CLONEBP_TIMING_CONFIG, *PCLONEBP_TIMING_CONFIG;

#define ACE_F_MAPS     (1u << 0)
#define ACE_F_MODS     (1u << 1)
#define ACE_F_KSYM     (1u << 2)
#define ACE_F_TRACERP  (1u << 3)
#define ACE_F_FS       (1u << 4)
#define ACE_F_COMM     (1u << 5)
#define ACE_F_PORT     (1u << 6)
#define ACE_F_PROP     (1u << 7)
#define ACE_F_FD       (1u << 8)
#define ACE_F_SMAPS    (1u << 9)
#define ACE_F_MASK     0x3FFu
#define ACE_F_NONE     0u

typedef struct _ACE_STAT
{
	uint32_t tgid;
	uint32_t features;
	uint64_t maps_drop;
	uint64_t mod_drop;
	uint64_t ksym_drop;
	uint64_t tracerp_hide;
	uint64_t fs_drop;
	uint64_t comm_drop;
	uint64_t port_drop;
	uint64_t smaps_drop;
	uint64_t fd_drop;
	uint64_t prop_hit;
} ACE_STAT, *PACE_STAT;

typedef struct _ACE_SET_REQUEST
{
	uint32_t tgid;
	uint32_t features;
	uint32_t verbose;
	uint32_t inte;
} ACE_SET_REQUEST, *PACE_SET_REQUEST;

#define ACE_QUERY_STAT       1
#define ACE_QUERY_FEATURES   2
#define ACE_QUERY_PKGNAME    3
#define ACE_PKGNAME_MAX      256

typedef struct _ACE_QUERY_REQUEST
{
	uint32_t cmd;
	uint32_t pid;
	uint32_t inte;      /* ACE_QUERY_INTE 输出: 0/1/ACE_INTE_UNSET (原 reserved0) */
	uint32_t verbose;   /* ACE_QUERY_INTE 输出: 0/1 (原 reserved1) */
	ACE_STAT stat;
	uint32_t features;
	char     pkgname[ACE_PKGNAME_MAX];
} ACE_QUERY_REQUEST, *PACE_QUERY_REQUEST;

#define PAGE_HOOK_REMOVE     0U
#define PAGE_HOOK_INSTALL    1U
#define PAGE_HOOK_PATCH_MAX  256U
#define PAGE_HOOK_VIEW_DATA  0U

typedef struct _PAGE_HOOK_REQUEST
{
	int32_t  pid;
	uint32_t action;
	uint64_t address;
	uint64_t patch_buffer;
	uint32_t patch_size;
	uint32_t flags;
} PAGE_HOOK_REQUEST;

typedef struct _HOOK_VIEW_REQUEST
{
	int32_t  pid;
	uint32_t view;
	uint64_t address;
} HOOK_VIEW_REQUEST;

#define PAGEHOOK_STAT_MAX_PAGES 16

typedef struct _PAGEHOOK_PAGE_INFO
{
	uint64_t va;
	uint32_t state;
	uint32_t pad;
	uint64_t ifault;
	uint64_t dfault;
} PAGEHOOK_PAGE_INFO;

typedef struct _PAGEHOOK_STAT
{
	uint32_t page_cnt;
	uint32_t page_cnt_used;
	uint64_t ifault;
	uint64_t dfault;
	uint64_t switch_cnt;
	uint64_t view_orig;
	PAGEHOOK_PAGE_INFO pages[PAGEHOOK_STAT_MAX_PAGES];
} PAGEHOOK_STAT;

typedef struct _SHAREMEM_REQUEST
{
	int32_t  pid;
	uint32_t protection;
	uint64_t size;
	uint64_t target_address;
	uint64_t caller_address;
	uint64_t allocated_size;
} SHAREMEM_REQUEST;

static_assert(sizeof(WRPBP_POINT_CONFIG) == 32, "WRPBP_POINT_CONFIG 必须 32 字节");
static_assert(sizeof(WRPBP_CONFIG) == 32, "WRPBP_CONFIG 必须 32 字节");
static_assert(sizeof(WRPBP_VEC_REQUEST) == 24, "WRPBP_VEC_REQUEST 必须 24 字节");
static_assert(sizeof(PAGE_HOOK_REQUEST) == 32, "PAGE_HOOK_REQUEST 必须 32 字节");
static_assert(sizeof(HOOK_VIEW_REQUEST) == 16, "HOOK_VIEW_REQUEST 必须 16 字节");
static_assert(sizeof(SHAREMEM_REQUEST) == 40, "SHAREMEM_REQUEST 必须 40 字节");

/* ==================================================================
 * v3 协议扩展 (2026.11) —— 与 kernel/comm.h 逐字段对应
 * 旧字段一个都没动, 旧调用代码不用改。
 * ================================================================== */

/* 写内存返回码 (OP_WRITE_MEM / OP_WRITE_BATCH_EX) */
#define BNKRN_WRITE_EUNMAPPED   (-14)   /* -EFAULT: 地址未映射 / 跨 VMA */
#define BNKRN_WRITE_EREADONLY   (-13)   /* -EACCES: 已映射但 VMA 不可写 */
#define BNKRN_WRITE_EINVAL      (-22)   /* -EINVAL: size==0 / 地址溢出 */
#define BNKRN_WRITE_EIO         (-5)    /* -EIO: 写后读回不一致 */

/* ---- 批量写 (每项状态) ---- */
#define BNKRN_BATCH_EX_MAX_ITEMS 1024

typedef struct _BATCH_ITEM_EX
{
	uintptr_t addr;
	size_t    size;
	void     *buffer;
	int32_t   status;   /* 出参: 0 / -errno */
	uint32_t  pad;
} BATCH_ITEM_EX;

typedef struct _BATCH_EX_REQUEST
{
	uint32_t count;
	uint32_t ok_count;
	uint32_t fail_count;
	uint32_t pad;
	BATCH_ITEM_EX items[];
} BATCH_EX_REQUEST;

/* ---- 内存差异快照 ---- */
#define BNKRN_SNAP_MAX        8
#define BNKRN_SNAP_LIST_MAX   (1u << 20)
#define BNKRN_SNAP_PAGE_MAX   (1u << 18)
#define BNKRN_SNAP_DIFF_MAX   8192

#define BNKRN_SNAP_MODE_LIST     0u
#define BNKRN_SNAP_MODE_PAGEHASH 1u
#define BNKRN_SNAP_VALUE_4       4u
#define BNKRN_SNAP_VALUE_8       8u

typedef struct _SNAP_CREATE_REQUEST
{
	uint32_t pid;
	uint32_t mode;
	uint32_t value_size;
	uint32_t pad;
	uint64_t start;
	uint64_t end;
	uint64_t addrs;
	uint32_t addr_count;
	int32_t  handle;       /* 出参 */
	uint32_t entry_count;  /* 出参 */
	uint32_t errors;       /* 出参 */
} SNAP_CREATE_REQUEST;

typedef struct _SNAP_DIFF_RECORD
{
	uint64_t addr;
	uint64_t old;
	uint64_t newval;   /* kernel 侧字段名 new; C++ 里 new 是关键字, 这里改名, 布局不变 */
} SNAP_DIFF_RECORD;

typedef struct _SNAP_DIFF_REQUEST
{
	int32_t  handle;
	uint32_t pad;
	uint64_t records;
	uint32_t capacity;
	uint32_t changed;    /* 出参 */
	uint32_t count;      /* 出参 */
	uint32_t truncated;  /* 出参 */
} SNAP_DIFF_REQUEST;

typedef struct _SNAP_INFO
{
	int32_t  handle;     /* 入参 */
	uint32_t mode;
	uint32_t pid;
	uint32_t value_size;
	uint64_t start;
	uint64_t end;
	uint32_t entries;
	uint32_t capacity;
	uint32_t changed;
	uint32_t truncated;
	uint32_t errors;
	uint32_t pad;
	uint64_t created_ms;
} SNAP_INFO;

/* ---- 指针反查 ---- */
#define BNKRN_PTRSCAN_MAX_RESULTS 4096

#define BNKRN_PTRSCAN_F_EXACT     0x1u
#define BNKRN_PTRSCAN_F_RANGE     0x2u
#define BNKRN_PTRSCAN_F_ALL_VMA   0x4u
#define BNKRN_PTRSCAN_F_RDONLY_OK 0x8u

#define BNKRN_PTRSCAN_IDLE    0u
#define BNKRN_PTRSCAN_RUNNING 1u
#define BNKRN_PTRSCAN_DONE    2u
#define BNKRN_PTRSCAN_STOPPED 3u
#define BNKRN_PTRSCAN_ERROR   4u

typedef struct _PTRSCAN_STATUS
{
	uint32_t state;
	uint32_t count;
	uint32_t max_results;
	uint32_t truncated;
	uint64_t target;
	uint64_t bytes_scanned;
	uint64_t total_bytes;
	uint64_t errors;
	int32_t  err;
	uint32_t pad;
} PTRSCAN_STATUS;

typedef struct _PTRSCAN_START_REQUEST
{
	uint32_t pid;
	uint32_t flags;
	uint64_t target;
	uint64_t span;
	uint64_t start;
	uint64_t end;
	uint32_t max_results;
	uint32_t pad;
} PTRSCAN_START_REQUEST;

typedef struct _PTRSCAN_GET_REQUEST
{
	uint32_t start_index;
	uint32_t capacity;
	uint64_t results;
	uint32_t count;      /* 出参 */
	uint32_t pad;
	PTRSCAN_STATUS status; /* 出参 */
} PTRSCAN_GET_REQUEST;

/* ---- 诊断旁路 ---- */
#define BNKRN_DIAG_VERSION   1u
#define BNKRN_DIAG_OPS       256
#define BNKRN_DIAG_WARN_MAX  32
#define BNKRN_DIAG_TAG_MAX   16
#define BNKRN_DIAG_CNT_MAX   16

#define BNKRN_CNT_WRITE_OK          0
#define BNKRN_CNT_WRITE_REJ_UNMAP   1
#define BNKRN_CNT_WRITE_REJ_RO      2
#define BNKRN_CNT_WRITE_REJ_ARG     3
#define BNKRN_CNT_WRITE_VERIFY_FAIL 4
#define BNKRN_CNT_TR_INVAL          5
#define BNKRN_CNT_HIDE_DROP         6
#define BNKRN_CNT_HIDE_FAIL         7
#define BNKRN_CNT_MAP_EVICT         8
#define BNKRN_CNT_SNAP_CHANGED      9
#define BNKRN_CNT_PTR_HIT          10
#define BNKRN_CNT_BP_ACT           11
#define BNKRN_CNT_BP_SKIP          12
#define BNKRN_CNT_AUTH_FAIL        13
#define BNKRN_CNT_PAGEHOOK_FAULT   14
#define BNKRN_CNT_RESERVED         15

typedef struct _BNKRN_DIAG_OPSTAT
{
	uint32_t op;
	uint32_t pad;
	uint64_t ok;
	uint64_t err;
	uint64_t ns_sum;
	uint64_t ns_max;
} BNKRN_DIAG_OPSTAT;

typedef struct _BNKRN_DIAG_WARN
{
	uint64_t ts_ms;
	uint32_t code;
	uint32_t pad;
	uint64_t v1;
	char     tag[BNKRN_DIAG_TAG_MAX];
} BNKRN_DIAG_WARN;

typedef struct _BNKRN_DIAG
{
	uint32_t version;
	uint32_t verbose;
	uint64_t uptime_ms;
	uint64_t ops_total;
	uint64_t ops_err;
	uint64_t cnt[BNKRN_DIAG_CNT_MAX];
	uint64_t tr_gen;
	uint32_t op_count;
	uint32_t warn_count;
	BNKRN_DIAG_OPSTAT ops[BNKRN_DIAG_OPS];
	BNKRN_DIAG_WARN   warns[BNKRN_DIAG_WARN_MAX];
	uint64_t map_reads;
	uint64_t map_hits;
	uint64_t map_misses;
	uint64_t map_evicts;
	uint64_t map_cached;
	uint64_t tr_hits;
	uint64_t tr_misses;
} BNKRN_DIAG;

typedef struct _BNKRN_DIAG_REQUEST
{
	uint32_t cmd;      /* 0=读统计 1=设 verbose */
	uint32_t verbose;
	BNKRN_DIAG diag;
} BNKRN_DIAG_REQUEST;

typedef struct _BNKRN_TRACE_ENTRY
{
	uint64_t ts_ns;
	uint64_t a1;
	uint32_t op;
	int32_t  ret;
} BNKRN_TRACE_ENTRY;

typedef struct _BNKRN_TRACE_REQUEST
{
	uint32_t cursor;
	uint32_t capacity;
	uint32_t count;
	uint32_t dropped;
	uint64_t seq;
	uint64_t entries;
} BNKRN_TRACE_REQUEST;

/* ---- 隐藏上限 ---- */
#define BNKRN_HIDE_FILE_CAP 64
#define BNKRN_HIDE_PID_CAP  256

typedef struct _HIDE_CFG_REQUEST
{
	uint32_t max_files;
	uint32_t max_pids;
	uint32_t cur_files;
	uint32_t cur_pids;
	uint32_t drops;
	uint32_t hooks;
} HIDE_CFG_REQUEST;

/* ---- 断点条件 / 动作 ---- */
#define BNKRN_COND_TARGET_WRPBP    0u
#define BNKRN_COND_TARGET_CLONEBP  1u

#define BNKRN_COND_SRC_REG   0u
#define BNKRN_COND_SRC_PC    1u
#define BNKRN_COND_SRC_SP    2u
#define BNKRN_COND_SRC_HITS  3u
#define BNKRN_COND_SRC_MEM   4u

#define BNKRN_COND_OP_EQ     0u
#define BNKRN_COND_OP_NE     1u
#define BNKRN_COND_OP_LT     2u
#define BNKRN_COND_OP_GT     3u
#define BNKRN_COND_OP_LE     4u
#define BNKRN_COND_OP_GE     5u
#define BNKRN_COND_OP_MASK   6u
#define BNKRN_COND_OP_RANGE  7u

#define BNKRN_ACT_WRITE_MEM  0x01u
#define BNKRN_ACT_REG        0x02u
#define BNKRN_ACT_FREG       0x04u
#define BNKRN_ACT_FPCR       0x08u
#define BNKRN_ACT_TPIDRRO    0x10u
#define BNKRN_ACT_SKIP       0x20u
#define BNKRN_ACT_ALL        0x3Fu

typedef struct _BNKRN_BP_COND_REQUEST
{
	uint32_t target;
	uint32_t point_index;   /* 0xFFFFFFFF = 全部 */
	uint32_t enable;
	uint32_t hit_mod;
	uint32_t src;
	uint32_t reg;
	uint32_t op;
	uint32_t action;
	uint64_t val;
	uint64_t val2;
	uint64_t mask;
	uint64_t addr;
} BNKRN_BP_COND_REQUEST;

/* ---- 缓存失效 / 诊断落盘 ---- */
#define BNKRN_FLUSH_TR   0x1u
#define BNKRN_FLUSH_MAP  0x2u

#define BNKRN_DIAG_DUMP_PATH_MAX 128

typedef struct _BNKRN_DIAG_DUMP_REQUEST
{
	uint64_t path;
	uint32_t len;
	uint32_t flags;
	uint64_t bytes;   /* 出参 */
} BNKRN_DIAG_DUMP_REQUEST;

/* ACE inte 生效值查询 (OP_ACE_QUERY + ACE_QUERY_INTE) */
#define ACE_QUERY_INTE     4
#define ACE_INTE_UNSET     0xFFFFFFFFu

static_assert(sizeof(BATCH_ITEM_EX) == 32, "BATCH_ITEM_EX 必须 32 字节");
static_assert(sizeof(SNAP_CREATE_REQUEST) == 56, "SNAP_CREATE_REQUEST 必须 56 字节");
static_assert(sizeof(SNAP_DIFF_RECORD) == 24, "SNAP_DIFF_RECORD 必须 24 字节");
static_assert(sizeof(SNAP_DIFF_REQUEST) == 32, "SNAP_DIFF_REQUEST 必须 32 字节");
static_assert(sizeof(PTRSCAN_STATUS) == 56, "PTRSCAN_STATUS 必须 56 字节");
static_assert(sizeof(PTRSCAN_START_REQUEST) == 48, "PTRSCAN_START_REQUEST 必须 48 字节");
static_assert(sizeof(PTRSCAN_GET_REQUEST) == 80, "PTRSCAN_GET_REQUEST 必须 80 字节");
static_assert(sizeof(BNKRN_TRACE_ENTRY) == 24, "BNKRN_TRACE_ENTRY 必须 24 字节");
static_assert(sizeof(BNKRN_BP_COND_REQUEST) == 64, "BNKRN_BP_COND_REQUEST 必须 64 字节");
static_assert(sizeof(HIDE_CFG_REQUEST) == 24, "HIDE_CFG_REQUEST 必须 24 字节");

class c_bnkrn
{
public:

	int clonebp_set(const CLONEBP_SET_REQUEST *req) { return xfer(OP_CLONEBP_SET, (uintptr_t)req); }
	int clonebp_remove() { return xfer(OP_CLONEBP_REMOVE, 0); }
	int clonebp_get_config(CLONEBP_CONFIG *out) { return out ? xfer(OP_CLONEBP_GET_CONFIG, (uintptr_t)out) : -1; }
	int clonebp_get_records(uint32_t idx, uint32_t start, CLONEBP_RECORD *recs, uint32_t cap, uint32_t *cnt)
	{
		CLONEBP_RECORDS_REQUEST r;
		memset(&r, 0, sizeof(r));
		r.point_index = idx; r.start_index = start; r.capacity = cap;
		r.records = recs; r.count_out = cnt;
		return xfer(OP_CLONEBP_GET_RECORDS, (uintptr_t)&r);
	}
	int clonebp_clear_records(int32_t idx) { int32_t a[2] = { idx, 0 }; return xfer(OP_CLONEBP_CLEAR_RECORDS, (uintptr_t)a); }
	int clonebp_refresh() { return xfer(OP_CLONEBP_REFRESH, 0); }

	int clonebp_set_timing(CLONEBP_TIMING_CONFIG *io) { return io ? xfer(OP_CLONEBP_TIMING, (uintptr_t)io) : -1; }


	int ace_set(uint32_t tgid) { ACE_SET_REQUEST r; memset(&r,0,sizeof(r)); r.tgid=tgid; r.features=0xFFFFFFFFu; r.verbose=2; r.inte=2; return xfer(OP_ACE_SET,(uintptr_t)&r); }
	int ace_verbose(int on) { ACE_SET_REQUEST r; memset(&r,0,sizeof(r)); r.tgid=0; r.features=0xFFFFFFFFu; r.verbose=on; r.inte=2; return xfer(OP_ACE_SET,(uintptr_t)&r); }
	int ace_inte(int mode) { ACE_SET_REQUEST r; memset(&r,0,sizeof(r)); r.tgid=0; r.features=0xFFFFFFFFu; r.verbose=2; r.inte=mode; return xfer(OP_ACE_SET,(uintptr_t)&r); }
	int ace_set_features(uint32_t mask) { ACE_SET_REQUEST r; memset(&r,0,sizeof(r)); r.tgid=0; r.features=mask; r.verbose=2; r.inte=2; return xfer(OP_ACE_SET,(uintptr_t)&r); }

	int ace_get_stat(ACE_STAT *out) { if(!out) return -1; ACE_QUERY_REQUEST r; memset(&r,0,sizeof(r)); r.cmd=ACE_QUERY_STAT; long ret=xfer(OP_ACE_QUERY,(uintptr_t)&r); if(ret==0) *out=r.stat; return (int)ret; }
	int ace_get_features(uint32_t *out) { if(!out) return -1; ACE_QUERY_REQUEST r; memset(&r,0,sizeof(r)); r.cmd=ACE_QUERY_FEATURES; long ret=xfer(OP_ACE_QUERY,(uintptr_t)&r); if(ret==0) *out=r.features; return (int)ret; }
	int ace_get_pkgname(uint32_t pid, char *out, uint32_t cap) { if(!out||!cap) return -1; ACE_QUERY_REQUEST r; memset(&r,0,sizeof(r)); r.cmd=ACE_QUERY_PKGNAME; r.pid=pid; long ret=xfer(OP_ACE_QUERY,(uintptr_t)&r); if(ret==0) { snprintf(out,cap,"%s",r.pkgname); } return (int)ret; }

	/* ---- 页级执行补丁 hook ---- */
	int page_hook(uintptr_t address, const void *patch, uint32_t size)
	{
		PAGE_HOOK_REQUEST r;
		memset(&r, 0, sizeof(r));
		r.pid = 0;
		r.action = PAGE_HOOK_INSTALL;
		r.address = (uint64_t)address;
		r.patch_buffer = (uint64_t)(uintptr_t)patch;
		r.patch_size = size;
		r.flags = 0;
		return (int)xfer(OP_PAGE_HOOK, (uintptr_t)&r);
	}

	int page_unhook(uintptr_t address)
	{
		PAGE_HOOK_REQUEST r;
		memset(&r, 0, sizeof(r));
		r.action = PAGE_HOOK_REMOVE;
		r.address = (uint64_t)address;
		return (int)xfer(OP_PAGE_HOOK, (uintptr_t)&r);
	}

	int page_set_view_data(uintptr_t address)
	{
		HOOK_VIEW_REQUEST r;
		memset(&r, 0, sizeof(r));
		r.view = PAGE_HOOK_VIEW_DATA;
		r.address = (uint64_t)address;
		return (int)xfer(OP_HOOK_VIEW, (uintptr_t)&r);
	}

	int page_hook_stat(PAGEHOOK_STAT *out)
	{
		if (!out) return -1;
		return (int)xfer(OP_PAGEHOOK_STAT, (uintptr_t)out);
	}

	/* ---- 跨进程共享物理页 ----
	 * 返回当前进程可直接访问的地址, target 侧地址写进 target_out。
	 */
	uintptr_t share_alloc(size_t size, uint32_t prot,
			      uintptr_t *target_out = nullptr,
			      size_t *allocated_out = nullptr)
	{
		SHAREMEM_REQUEST r;
		memset(&r, 0, sizeof(r));
		r.size = (uint64_t)size;
		r.protection = prot;
		if (xfer(OP_MEM_ALLOC, (uintptr_t)&r) != 0)
			return 0;
		if (target_out)    *target_out = (uintptr_t)r.target_address;
		if (allocated_out) *allocated_out = (size_t)r.allocated_size;
		return (uintptr_t)r.caller_address;
	}

	int share_free(uintptr_t target_address)
	{
		SHAREMEM_REQUEST r;
		memset(&r, 0, sizeof(r));
		r.target_address = (uint64_t)target_address;
		return (int)xfer(OP_MEM_FREE, (uintptr_t)&r);
	}

	int ace_enable_feature(uint32_t bit, bool on)
	{
		uint32_t cur = 0;
		if (ace_get_features(&cur) < 0) return -1;
		cur = on ? (cur | bit) : (cur & ~bit);
		return ace_set_features(cur);
	}

	/* ================= v3 扩展 ================= */

	/* inte 生效值读回: 0=接管重建 1=只摘除 ACE_INTE_UNSET=从未设置 */
	int ace_get_inte(uint32_t *inte, uint32_t *verbose)
	{
		ACE_QUERY_REQUEST r;
		long ret;

		if (!inte) return -1;
		memset(&r, 0, sizeof(r));
		r.cmd = ACE_QUERY_INTE;
		ret = xfer(OP_ACE_QUERY, (uintptr_t)&r);
		if (ret == 0)
		{
			*inte = r.inte;
			if (verbose) *verbose = r.verbose;
		}
		return (int)ret;
	}

	/* 鉴权: 驱动 insmod 时给了 auth_token 才需要, 连接后第一条发它 */
	int auth(uint64_t token) { return (int)xfer(OP_AUTH, (uintptr_t)token); }

	/* 写内存 (errno 语义): 0 / BNKRN_WRITE_EUNMAPPED / EREADONLY / EIO */
	long write_mem_ex(uintptr_t addr, const void *buf, size_t size)
	{
		COPY_MEMORY cm;

		if (!buf || !size) return -1;
		memset(&cm, 0, sizeof(cm));
		cm.pid = pid;
		cm.addr = addr;
		cm.buffer = (void *)buf;
		cm.size = size;
		return xfer(OP_WRITE_MEM, (uintptr_t)&cm);
	}

	/* 批量写 + 每项状态; 返回 0 表示请求处理完, 逐项看 items[i].status */
	long write_batch_ex(BATCH_ITEM_EX *items, uint32_t count)
	{
		size_t total;
		BATCH_EX_REQUEST *req;
		long ret;

		if (!items || !count || count > BNKRN_BATCH_EX_MAX_ITEMS)
			return -1;
		total = sizeof(BATCH_EX_REQUEST) + (size_t)count * sizeof(BATCH_ITEM_EX);
		req = (BATCH_EX_REQUEST *)malloc(total);
		if (!req) return -1;
		memset(req, 0, total);
		req->count = count;
		memcpy(req->items, items, (size_t)count * sizeof(BATCH_ITEM_EX));
		ret = xfer(OP_WRITE_BATCH_EX, (uintptr_t)req);
		if (ret == 0)
			memcpy(items, req->items, (size_t)count * sizeof(BATCH_ITEM_EX));
		free(req);
		return ret;
	}

	/* ---- 内存差异快照 ---- */
	int snap_create_list(const uint64_t *addrs, uint32_t count,
			     uint32_t value_size, int32_t *handle_out)
	{
		SNAP_CREATE_REQUEST r;
		long ret;

		if (!addrs || !count || !handle_out) return -1;
		memset(&r, 0, sizeof(r));
		r.pid = (uint32_t)pid;
		r.mode = BNKRN_SNAP_MODE_LIST;
		r.value_size = value_size ? value_size : BNKRN_SNAP_VALUE_8;
		r.addrs = (uint64_t)(uintptr_t)addrs;
		r.addr_count = count;
		ret = xfer(OP_SNAP_CREATE, (uintptr_t)&r);
		if (ret == 0) *handle_out = r.handle;
		return (int)ret;
	}

	int snap_create_range(uint64_t start, uint64_t end, int32_t *handle_out)
	{
		SNAP_CREATE_REQUEST r;
		long ret;

		if (!handle_out || end <= start) return -1;
		memset(&r, 0, sizeof(r));
		r.pid = (uint32_t)pid;
		r.mode = BNKRN_SNAP_MODE_PAGEHASH;
		r.start = start;
		r.end = end;
		ret = xfer(OP_SNAP_CREATE, (uintptr_t)&r);
		if (ret == 0) *handle_out = r.handle;
		return (int)ret;
	}

	int snap_take(int32_t handle) { return (int)xfer(OP_SNAP_TAKE, (uintptr_t)&handle); }

	int snap_diff(int32_t handle, SNAP_DIFF_RECORD *recs, uint32_t capacity,
		      uint32_t *changed, uint32_t *truncated)
	{
		SNAP_DIFF_REQUEST r;
		long ret;

		if (!recs || !capacity) return -1;
		memset(&r, 0, sizeof(r));
		r.handle = handle;
		r.records = (uint64_t)(uintptr_t)recs;
		r.capacity = capacity;
		ret = xfer(OP_SNAP_DIFF, (uintptr_t)&r);
		if (ret == 0)
		{
			if (changed) *changed = r.changed;
			if (truncated) *truncated = r.truncated;
		}
		return (int)ret;
	}

	int snap_destroy(int32_t handle) { return (int)xfer(OP_SNAP_DESTROY, (uintptr_t)&handle); }
	int snap_info(SNAP_INFO *io) { return io ? (int)xfer(OP_SNAP_INFO, (uintptr_t)io) : -1; }

	/* ---- 指针反查 (异步) ---- */
	int ptrscan_start(uint64_t target, uint64_t span, uint32_t flags,
			  uint64_t start = 0, uint64_t end = 0,
			  uint32_t max_results = 0)
	{
		PTRSCAN_START_REQUEST r;

		memset(&r, 0, sizeof(r));
		r.pid = (uint32_t)pid;
		r.flags = flags;
		r.target = target;
		r.span = span;
		r.start = start;
		r.end = end;
		r.max_results = max_results;
		return (int)xfer(OP_PTRSCAN_START, (uintptr_t)&r);
	}

	int ptrscan_get(uint64_t *out, uint32_t start_index, uint32_t capacity,
			uint32_t *count_out, PTRSCAN_STATUS *st_out)
	{
		PTRSCAN_GET_REQUEST r;
		long ret;

		if (!out || !capacity) return -1;
		memset(&r, 0, sizeof(r));
		r.start_index = start_index;
		r.capacity = capacity;
		r.results = (uint64_t)(uintptr_t)out;
		ret = xfer(OP_PTRSCAN_GET, (uintptr_t)&r);
		if (ret == 0)
		{
			if (count_out) *count_out = r.count;
			if (st_out) *st_out = r.status;
		}
		return (int)ret;
	}

	int ptrscan_stop() { return (int)xfer(OP_PTRSCAN_STOP, 0); }

	/* ---- 诊断旁路 (BNKRN_DIAG ~11.7KB, 由调用方提供缓冲) ---- */
	int diag(BNKRN_DIAG *out)
	{
		BNKRN_DIAG_REQUEST *r;
		long ret;

		if (!out) return -1;
		r = (BNKRN_DIAG_REQUEST *)calloc(1, sizeof(*r));
		if (!r) return -1;
		r->cmd = 0;
		ret = xfer(OP_DIAG, (uintptr_t)r);
		if (ret == 0) *out = r->diag;
		free(r);
		return (int)ret;
	}

	int diag_set_verbose(uint32_t level)
	{
		BNKRN_DIAG_REQUEST *r;
		long ret;

		r = (BNKRN_DIAG_REQUEST *)calloc(1, sizeof(*r));
		if (!r) return -1;
		r->cmd = 1;
		r->verbose = level;
		ret = xfer(OP_DIAG, (uintptr_t)r);
		free(r);
		return (int)ret;
	}

	int diag_trace(BNKRN_TRACE_ENTRY *ents, uint32_t capacity,
		       uint32_t *cursor, uint32_t *count_out)
	{
		BNKRN_TRACE_REQUEST r;
		long ret;

		if (!ents || !capacity) return -1;
		memset(&r, 0, sizeof(r));
		r.cursor = cursor ? *cursor : 0;
		r.capacity = capacity;
		r.entries = (uint64_t)(uintptr_t)ents;
		ret = xfer(OP_DIAG_TRACE, (uintptr_t)&r);
		if (ret == 0)
		{
			if (cursor) *cursor = (uint32_t)r.seq;
			if (count_out) *count_out = r.count;
		}
		return (int)ret;
	}

	int diag_dump(const char *path = nullptr, uint32_t flags = 1)
	{
		BNKRN_DIAG_DUMP_REQUEST r;

		memset(&r, 0, sizeof(r));
		r.path = (uint64_t)(uintptr_t)path;
		r.len = path ? (uint32_t)strlen(path) + 1 : 0;
		r.flags = flags;
		return (int)xfer(OP_DIAG_DUMP, (uintptr_t)&r);
	}

	/* ---- 隐藏上限 ---- */
	int hide_cfg(HIDE_CFG_REQUEST *io) { return io ? (int)xfer(OP_HIDE_CFG, (uintptr_t)io) : -1; }

	/* ---- 断点条件 / 动作 ---- */
	int bp_cond(const BNKRN_BP_COND_REQUEST *c)
	{
		BNKRN_BP_COND_REQUEST r;

		if (!c) return -1;
		r = *c;
		return (int)xfer(OP_BP_COND, (uintptr_t)&r);
	}

	int bp_cond_clear(uint32_t target, uint32_t point_index)
	{
		BNKRN_BP_COND_REQUEST r;

		memset(&r, 0, sizeof(r));
		r.target = target;
		r.point_index = point_index;
		r.enable = 0;
		return (int)xfer(OP_BP_COND, (uintptr_t)&r);
	}

	/* ---- 缓存失效 ---- */
	int cache_flush(uint32_t flags = BNKRN_FLUSH_TR | BNKRN_FLUSH_MAP)
	{
		return (int)xfer(OP_CACHE_FLUSH, (uintptr_t)flags);
	}

private:
	int fd;
	int nl_fd;
	int nl_unit;
	uint32_t nl_seq;
	pid_t pid;
	bool bound;
	pthread_mutex_t mtx;

	long xfer_impl(unsigned int op, uintptr_t arg)
	{
		long ret;

		pthread_mutex_lock(&mtx);
		ret = xfer_locked(op, arg);
		pthread_mutex_unlock(&mtx);
		return ret;
	}

	long xfer_locked(unsigned int op, uintptr_t arg)
	{
		if (nl_fd >= 0)
		{
			unsigned char sbuf[NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)];
			unsigned char rbuf[NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)];
			struct nlmsghdr *nlh, *rnlh;
			struct sockaddr_nl sa;
			struct iovec iov;
			struct msghdr msg;
			BNKRN_NL_MSG *m;
			ssize_t n;

			memset(sbuf, 0, sizeof(sbuf));
			nlh = (struct nlmsghdr *)sbuf;
			nlh->nlmsg_len = NLMSG_LENGTH(sizeof(BNKRN_NL_MSG));
			nlh->nlmsg_seq = ++nl_seq;
			nlh->nlmsg_pid = 0;

			m = (BNKRN_NL_MSG *)NLMSG_DATA(nlh);
			m->magic = BNKRN_NL_MAGIC;
			m->op = op;
			m->arg = (uint64_t)arg;
			m->result = 0;

			memset(&sa, 0, sizeof(sa));
			sa.nl_family = AF_NETLINK;
			iov.iov_base = sbuf;
			iov.iov_len = nlh->nlmsg_len;
			memset(&msg, 0, sizeof(msg));
			msg.msg_name = &sa;
			msg.msg_namelen = sizeof(sa);
			msg.msg_iov = &iov;
			msg.msg_iovlen = 1;

			if (sendmsg(nl_fd, &msg, 0) < 0)
				return -errno;

			n = recv(nl_fd, rbuf, sizeof(rbuf), MSG_DONTWAIT);
			if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			{
				for (int attempt = 0; attempt < 2; attempt++)
				{
					struct pollfd pfd;
					int pr;

					pfd.fd = nl_fd;
					pfd.events = POLLIN;
					pfd.revents = 0;
					pr = poll(&pfd, 1, 50);
					if (pr > 0)
					{
						n = recv(nl_fd, rbuf, sizeof(rbuf), MSG_DONTWAIT);
						break;
					}
					if (pr < 0 && errno != EINTR)
						return -errno;
				}
			}
			if (n < (ssize_t)(NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)))
				return (n < 0) ? -errno : -ETIMEDOUT;

			rnlh = (struct nlmsghdr *)rbuf;
			if (rnlh->nlmsg_len < NLMSG_LENGTH(sizeof(BNKRN_NL_MSG)))
				return -EBADMSG;
			m = (BNKRN_NL_MSG *)NLMSG_DATA(rnlh);
			if (m->magic != BNKRN_NL_MAGIC)
				return -EBADMSG;
			return (long)m->result;
		}
		return ioctl(fd, op, arg);
	}
public:
	template <typename T>
	long xfer(unsigned int op, T arg)
	{
		return xfer_impl(op, (uintptr_t)arg);
	}

	explicit c_bnkrn(int unit = BNKRN_NL_DEFAULT_UNIT)
	{
		fd = -1;
		nl_unit = -1;
		bound = false;
		nl_seq = 0;
		pid = 0;
		pthread_mutex_init(&mtx, NULL);
		frame_.attach(this);
		snap_.attach(this);

		if (unit <= 0)
		{
			for (int u = BNKRN_NL_UNIT_MIN; u <= BNKRN_NL_UNIT_MAX; ++u)
			{
				if (try_unit(u))
					break;
			}
			if (nl_fd < 0)
				printf("[ - ] netlink 探测 %d..%d 全部失败, 请确认已加载\n",
				       BNKRN_NL_UNIT_MIN, BNKRN_NL_UNIT_MAX);
			return;
		}
		if (!try_unit(unit))
			printf("[ - ] netlink unit=%d 不可用: %s\n", unit, strerror(errno));
	}

	bool try_unit(int unit)
	{
		struct sockaddr_nl sa;

		int fd = socket(AF_NETLINK, SOCK_RAW, unit);

		if (fd < 0)
			return false;
		memset(&sa, 0, sizeof(sa));
		sa.nl_family = AF_NETLINK;
		sa.nl_pid = (uint32_t)getpid();
		if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 &&
		    errno != EADDRINUSE)
		{
			close(fd);
			return false;
		}
		nl_fd = fd;
		nl_unit = unit;
		return true;
	}

	explicit c_bnkrn(const char *dev)
	{
		fd = -1;
		nl_fd = -1;
		nl_unit = -1;
		bound = false;
		nl_seq = 0;
		pid = 0;
		pthread_mutex_init(&mtx, NULL);
		frame_.attach(this);
		snap_.attach(this);

		fd = open(dev, O_RDWR);
		if (fd < 0)
			printf("[ - ] open %s 失败: %s\n", dev, strerror(errno));
	}

	~c_bnkrn()
	{
		snap_.stop();
		if (bound)
			xfer_locked(OP_UNBIND, 0);
		if (fd >= 0)
			close(fd);
		if (nl_fd >= 0)
			close(nl_fd);
		pthread_mutex_destroy(&mtx);
	}

	bool ok() const { return fd > 0 || nl_fd > 0; }
	bool is_bound() const { return bound; }
	pid_t target_pid() const { return pid; }
	int netlink_unit() const { return nl_unit; }

	bool initialize(pid_t target)
	{
		if (xfer_impl(OP_BIND, (uintptr_t)target) != 0)
		{
			printf("[ - ] bind pid %d 失败\n", target);
			return false;
		}
		pid = target;
		bound = true;
		return true;
	}

	int unbind()
	{
		int ret = (int)xfer_impl(OP_UNBIND, 0);

		bound = false;
		pid = 0;
		return ret;
	}

	int wrpbp_set(const WRPBP_POINT_CONFIG *points, uint32_t count)
	{
		if (!points || !count || !bound || pid <= 0)
			return -1;

		size_t need = sizeof(WRPBP_SET_REQUEST) +
			      (size_t)count * sizeof(WRPBP_POINT_CONFIG);
		WRPBP_SET_REQUEST *req = (WRPBP_SET_REQUEST *)calloc(1, need);
		int ret;

		if (!req)
			return -1;
		req->pid = (uint32_t)pid;
		req->point_count = count;
		memcpy(req->points, points, (size_t)count * sizeof(*points));
		ret = (int)xfer_impl(OP_WRPBP_SET, (uintptr_t)req);
		free(req);
		return ret;
	}

	int wrpbp_set_one(uint64_t watch_addr, uint32_t watch_len = 4,
			  uint32_t type = BP_TYPE_WRITE)
	{
		WRPBP_POINT_CONFIG pt;

		memset(&pt, 0, sizeof(pt));
		pt.watch_addr = watch_addr;
		pt.watch_len = watch_len;
		pt.type = type;
		pt.components = HWBP_MASK_ALL;
		return wrpbp_set(&pt, 1);
	}

	int wrpbp_remove() { return (int)xfer_impl(OP_WRPBP_REMOVE, 0); }

	int wrpbp_get_config(WRPBP_CONFIG *out)
	{
		return out ? (int)xfer_impl(OP_WRPBP_GET_CONFIG, (uintptr_t)out) : -1;
	}

	int wrpbp_set_vec(int32_t point_index, uint32_t enable,
			  float x, float y, float z, uint32_t mask = HWBP_MASK_ALL)
	{
		WRPBP_VEC_REQUEST r;

		memset(&r, 0, sizeof(r));
		r.point_index = point_index;
		r.enable = enable;
		memcpy(&r.x, &x, sizeof(r.x));
		memcpy(&r.y, &y, sizeof(r.y));
		memcpy(&r.z, &z, sizeof(r.z));
		r.mask = mask;
		return (int)xfer_impl(OP_WRPBP_SET_VEC, (uintptr_t)&r);
	}

	int wrpbp_set_vec_f(int32_t point_index, uint32_t enable,
			    float x, float y, float z,
			    uint32_t mask = HWBP_MASK_ALL)
	{
		return wrpbp_set_vec(point_index, enable, x, y, z, mask);
	}

	int wrpbp_set_vec_bits(int32_t point_index, uint32_t enable,
			       uint32_t xb, uint32_t yb, uint32_t zb,
			       uint32_t mask = HWBP_MASK_ALL)
	{
		WRPBP_VEC_REQUEST r;

		memset(&r, 0, sizeof(r));
		r.point_index = point_index;
		r.enable = enable;
		r.x = xb; r.y = yb; r.z = zb;
		r.mask = mask;
		return (int)xfer_impl(OP_WRPBP_SET_VEC, (uintptr_t)&r);
	}

	int wrpbp_pause()
	{
		return wrpbp_set_vec(-1, 0, 0.0f, 0.0f, 0.0f, HWBP_MASK_ALL);
	}

	int wrpbp_set_fregs(int32_t point_index, uint32_t freg_base,
			    uint32_t freg_mask, const float *vals, uint32_t count)
	{
		WRPBP_FREGS_REQUEST r;
		uint32_t k, n = count;

		if (n > CLONEBP_FREG_MAX)
			n = CLONEBP_FREG_MAX;
		memset(&r, 0, sizeof(r));
		r.point_index = point_index;
		r.freg_base = freg_base;
		r.freg_mask = freg_mask;
		for (k = 0; k < n; ++k)
			memcpy(&r.freg_val[k], &vals[k], sizeof(r.freg_val[k]));
		return (int)xfer_impl(OP_WRPBP_SET_FREGS, (uintptr_t)&r);
	}

	/* 全宽 + FPCR + TPIDRRO 版本: 直接填整个 WRPBP_FREGS_REQUEST */
	int wrpbp_set_fregs_ex(const WRPBP_FREGS_REQUEST &r)
	{
		return (int)xfer_impl(OP_WRPBP_SET_FREGS, (uintptr_t)&r);
	}

	int wrpbp_get_records(uint32_t point_index, uint32_t start,
			      HWBP_RECORD *recs, uint32_t cap, uint32_t *cnt)
	{
		WRPBP_RECORDS_REQUEST r;

		if (!recs || !cap)
			return -1;
		memset(&r, 0, sizeof(r));
		r.point_index = point_index;
		r.start_index = start;
		r.capacity = cap;
		r.records = recs;
		r.count_out = cnt;
		return (int)xfer_impl(OP_WRPBP_GET_RECORDS, (uintptr_t)&r);
	}

	int wrpbp_clear_records(int32_t point_index = -1)
	{
		return (int)xfer_impl(OP_WRPBP_CLEAR_RECORDS,
				      (uintptr_t)(intptr_t)point_index);
	}

	int wrpbp_skip_active()
	{
		WRPBP_CONFIG cfg;

		if (wrpbp_get_config(&cfg) != 0)
			return -1;
		return cfg.skipped ? 1 : 0;
	}

	int set_mode(int mode)
	{
		MODE_REQUEST mr;

		mr.mode = (uint32_t)mode;
		return (int)xfer_impl(OP_SET_MODE, (uintptr_t)&mr);
	}

	int set_fast() { return set_mode(MODE_FAST); }
	int set_safe() { return set_mode(MODE_SAFE); }

	bool read(uintptr_t addr, void *buffer, size_t size)
	{
		COPY_MEMORY cm;

		cm.pid = pid;
		cm.addr = addr;
		cm.buffer = buffer;
		cm.size = size;
		return xfer_impl(OP_READ_MEM, (uintptr_t)&cm) == 0;
	}

	bool write(uintptr_t addr, const void *buffer, size_t size)
	{
		COPY_MEMORY cm;

		cm.pid = pid;
		cm.addr = addr;
		cm.buffer = (void *)buffer;
		cm.size = size;
		return xfer_impl(OP_WRITE_MEM, (uintptr_t)&cm) == 0;
	}

	template <typename T>
	T read(uintptr_t addr)
	{
		T res;

		memset(&res, 0, sizeof(T));
		read(addr, &res, sizeof(T));
		return res;
	}

	template <typename T>
	bool write(uintptr_t addr, T value)
	{
		return write(addr, &value, sizeof(T));
	}

	int read_batch(const uintptr_t *addrs, void **buffers, const size_t *sizes, uint32_t count)
	{
		BATCH_REQUEST *req;
		size_t total;
		int ret;

		if (count == 0 || count > 1024 || !addrs || !buffers || !sizes)
			return -1;
		total = sizeof(BATCH_REQUEST) + (size_t)count * sizeof(BATCH_ITEM);
		req = (BATCH_REQUEST *)malloc(total);
		if (!req)
			return -1;
		req->count = count;
		req->reserved = 0;
		for (uint32_t i = 0; i < count; i++)
		{
			req->items[i].addr = addrs[i];
			req->items[i].size = sizes[i];
			req->items[i].buffer = buffers[i];
		}
		ret = (int)xfer_impl(OP_READ_BATCH, (uintptr_t)req);
		free(req);
		return ret;
	}

	int write_batch(const uintptr_t *addrs, void **buffers, const size_t *sizes, uint32_t count)
	{
		BATCH_REQUEST *req;
		size_t total;
		int ret;

		if (count == 0 || count > 1024 || !addrs || !buffers || !sizes)
			return -1;
		total = sizeof(BATCH_REQUEST) + (size_t)count * sizeof(BATCH_ITEM);
		req = (BATCH_REQUEST *)malloc(total);
		if (!req)
			return -1;
		req->count = count;
		req->reserved = 0;
		for (uint32_t i = 0; i < count; i++)
		{
			req->items[i].addr = addrs[i];
			req->items[i].size = sizes[i];
			req->items[i].buffer = buffers[i];
		}
		ret = (int)xfer_impl(OP_WRITE_BATCH, (uintptr_t)req);
		free(req);
		return ret;
	}

	template <typename C>
	int read_batch(const C &items)
	{
		uint32_t n = (uint32_t)items.size();
		uintptr_t *a;
		void **b;
		size_t *s;
		int ret;

		if (n == 0 || n > 1024)
			return -1;
		a = (uintptr_t *)malloc(sizeof(uintptr_t) * n);
		b = (void **)malloc(sizeof(void *) * n);
		s = (size_t *)malloc(sizeof(size_t) * n);
		if (!a || !b || !s) {
			free(a); free(b); free(s);
			return -1;
		}
		for (uint32_t i = 0; i < n; ++i) {
			a[i] = items[i].addr;
			b[i] = items[i].buffer;
			s[i] = items[i].size;
		}
		ret = read_batch(a, b, s, n);
		free(a); free(b); free(s);
		return ret;
	}

	template <typename C>
	int write_batch(const C &items)
	{
		uint32_t n = (uint32_t)items.size();
		uintptr_t *a;
		void **b;
		size_t *s;
		int ret;

		if (n == 0 || n > 1024)
			return -1;
		a = (uintptr_t *)malloc(sizeof(uintptr_t) * n);
		b = (void **)malloc(sizeof(void *) * n);
		s = (size_t *)malloc(sizeof(size_t) * n);
		if (!a || !b || !s) {
			free(a); free(b); free(s);
			return -1;
		}
		for (uint32_t i = 0; i < n; ++i) {
			a[i] = items[i].addr;
			b[i] = items[i].buffer;
			s[i] = items[i].size;
		}
		ret = write_batch(a, b, s, n);
		free(a); free(b); free(s);
		return ret;
	}

	struct FieldRef
	{
		size_t off;
		size_t size;
		void *dst;
	};

	int read_fields(uintptr_t base, const FieldRef *fields, int count)
	{
		BATCH_REQUEST *req;
		size_t total;
		int ret;

		if (!fields || count <= 0)
			return -1;
		if (count > 256)
			count = 256;
		total = sizeof(BATCH_REQUEST) + (size_t)count * sizeof(BATCH_ITEM);
		req = (BATCH_REQUEST *)malloc(total);
		if (!req)
			return -1;
		req->count = (uint32_t)count;
		req->reserved = 0;
		for (int i = 0; i < count; i++)
		{
			req->items[i].addr = base + fields[i].off;
			req->items[i].size = fields[i].size;
			req->items[i].buffer = fields[i].dst;
		}
		ret = (int)xfer_impl(OP_READ_BATCH, (uintptr_t)req);
		free(req);
		return ret;
	}

	uintptr_t get_module_base(const char *name)
	{
		MODULE_BASE mb;
		char buf[0x100] = {0};

		if (!name)
			return 0;
		strncpy(buf, name, sizeof(buf) - 1);
		mb.pid = pid;
		mb.name = buf;
		mb.base = 0;
		if (xfer_impl(OP_MODULE_BASE, (uintptr_t)&mb) != 0)
			return 0;
		return mb.base;
	}

	uintptr_t base_plus(const char *name, uintptr_t off)
	{
		uintptr_t b = get_module_base(name);

		return b ? b + off : 0;
	}

	void *map(uintptr_t target_va, size_t length)
	{
		if (fd < 0)
			return MAP_FAILED;
		return mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
		            (off_t)(target_va & ~(uintptr_t)(getpagesize() - 1)));
	}

	static void unmap(void *p, size_t length)
	{
		if (p && p != MAP_FAILED)
			munmap(p, length);
	}

	void *map_target(uintptr_t va, size_t length)
	{
		uintptr_t page = va & ~(uintptr_t)(getpagesize() - 1);
		size_t span = length + (size_t)(va - page);
		void *p;

		if (fd < 0)
			return NULL;
		p = mmap(NULL, span, PROT_READ, MAP_SHARED, fd, (off_t)page);
		if (p == MAP_FAILED)
			return NULL;
		return (char *)p + (va - page);
	}

	void unmap_target(void *p, uintptr_t va, size_t length)
	{
		uintptr_t page = va & ~(uintptr_t)(getpagesize() - 1);
		size_t span = length + (size_t)(va - page);

		if (p)
			munmap((char *)p - (va - page), span);
	}

	int hide_file(const char *path) { return (int)xfer_impl(OP_HIDE_FILE, (uintptr_t)path); }
	int hide_process(pid_t target) { return (int)xfer_impl(OP_HIDE_PROCESS, (uintptr_t)target); }
	int unhide_all() { return (int)xfer_impl(OP_UNHIDE_ALL, 0); }

	int kgsl_hide(pid_t target) { return (int)xfer_impl(OP_KGSL_HIDE, (uintptr_t)target); }
	int kgsl_hook() { return (int)xfer_impl(OP_KGSL_HOOK, 0); }

	int gyro_install(pid_t target) { return (int)xfer_impl(OP_GYRO_INSTALL, (uintptr_t)target); }
	int gyro_remove() { return (int)xfer_impl(OP_GYRO_REMOVE, 0); }

	int gyro_set(float rx, float ry, float rz)
	{
		GYRO_REQUEST gr;
		union { float f; uint32_t u; } c;

		c.f = rx; gr.rx = c.u;
		c.f = ry; gr.ry = c.u;
		c.f = rz; gr.rz = c.u;
		return (int)xfer_impl(OP_GYRO_SET, (uintptr_t)&gr);
	}

	int gyro_enable(bool enabled) { return (int)xfer_impl(OP_GYRO_ENABLE, (uintptr_t)(enabled ? 1 : 0)); }
	int gyro_stop() { return (int)xfer_impl(OP_GYRO_STOP, 0); }
	int gyro_resume() { return (int)xfer_impl(OP_GYRO_RESUME, 0); }

	class Frame
	{
	public:
		Frame() : owner_(NULL), gen_(1)
		{
			memset(tab_, 0, sizeof(tab_));
		}

		explicit Frame(c_bnkrn *owner) : owner_(owner), gen_(1)
		{
			memset(tab_, 0, sizeof(tab_));
		}

		void attach(c_bnkrn *owner) { owner_ = owner; }

		void begin()
		{
			if (++gen_ == 0)
			{
				gen_ = 1;
				memset(tab_, 0, sizeof(tab_));
			}
		}

		bool read(uintptr_t addr, uint64_t &out)
		{
			Slot &s = tab_[(addr >> 3) & (kSlots - 1)];

			if (s.gen == gen_ && s.addr == addr)
			{
				out = s.val;
				++hits_;
				return true;
			}
			if (!owner_ || !owner_->read(addr, &out, sizeof(out)))
				return false;
			s.addr = addr;
			s.val = out;
			s.gen = gen_;
			return true;
		}

		int hit_stats() const { return hits_; }
		void reset_stats() { hits_ = 0; }

	private:
		enum { kSlots = 2048 };
		struct Slot
		{
			uintptr_t addr;
			uint64_t val;
			uint32_t gen;
			uint32_t pad;
		};

		c_bnkrn *owner_;
		Slot tab_[kSlots];
		uint32_t gen_;
		int hits_;
	};

	template <typename T>
	class Snapshot
	{
	public:
		Snapshot() : owner_(NULL), v_(0), ok_(false), addr_(0), hz_(60), run_(false) {}
		explicit Snapshot(c_bnkrn *owner) : owner_(owner), v_(0), ok_(false), addr_(0), hz_(60), run_(false) {}
		~Snapshot() { stop(); }

		void attach(c_bnkrn *owner) { owner_ = owner; }

		void start(uintptr_t addr, int hz = 60)
		{
			stop();
			addr_ = addr;
			hz_ = (hz < 1) ? 1 : (hz > 240 ? 240 : hz);
			run_.store(true);
			th_ = std::thread(&Snapshot::loop, this);
		}

		void start(c_bnkrn *owner, uintptr_t addr, int hz = 60)
		{
			attach(owner);
			start(addr, hz);
		}

		void stop()
		{
			run_.store(false);
			if (th_.joinable())
				th_.join();
		}

		T value() const { return (T)v_.load(std::memory_order_relaxed); }
		bool fresh() const { return ok_.load(std::memory_order_relaxed); }

	private:
		void loop()
		{
			const long period_us = 1000000L / hz_;

			while (run_.load(std::memory_order_relaxed))
			{
				uint64_t tmp = 0;

				if (owner_ && owner_->read(addr_, &tmp, sizeof(tmp)))
				{
					v_.store(tmp, std::memory_order_relaxed);
					ok_.store(true, std::memory_order_relaxed);
				}
				usleep((useconds_t)period_us);
			}
		}

		c_bnkrn *owner_;
		std::atomic<uint64_t> v_;
		std::atomic<bool> ok_;
		uintptr_t addr_;
		int hz_;
		std::thread th_;
		std::atomic<bool> run_;
	};

	static c_bnkrn &instance(pid_t target = 0, int unit = BNKRN_NL_DEFAULT_UNIT)
	{
		static c_bnkrn inst(unit);

		if (target > 0 && !inst.is_bound())
			inst.initialize(target);
		return inst;
	}

	void frame_begin() { frame_.begin(); }
	bool frame_read(uintptr_t addr, uint64_t &out) { return frame_.read(addr, out); }
	template <typename T>
	bool frame_read(uintptr_t addr, T &out)
	{
		uint64_t v = 0;

		if (!frame_.read(addr, v))
			return false;
		out = (T)v;
		return true;
	}
	int frame_hits() const { return frame_.hit_stats(); }
	void frame_reset_stats() { frame_.reset_stats(); }

	bool snap_start(uintptr_t addr, int hz = 60) { snap_.start(addr, hz); return true; }
	void snap_stop() { snap_.stop(); }
	uint64_t snap_u64() const { return (uint64_t)snap_.value(); }
	template <typename T>
	T snap_value() const { return (T)snap_.value(); }
	bool snap_fresh() const { return snap_.fresh(); }

private:
	Frame frame_;
	Snapshot<uint64_t> snap_;

};

#ifdef BNKRN_ENABLE_LEGACY_GLOBAL_DRIVER
static c_bnkrn *driver = &c_bnkrn::instance();
#endif


/* ================ v4 协议扩展 ================ */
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

#endif
