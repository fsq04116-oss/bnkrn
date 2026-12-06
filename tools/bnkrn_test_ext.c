/*
 * bnkrn_test_ext.c — Bnkrn_driver v3 扩展能力测试 (OP 0x60..0x6F)
 *
 * 为什么单独一个文件: tools/bnkrn_test.c 是旧协议的全量测试, 改动它风险大;
 * 这里只覆盖 v3 新增的 16 个 op 与「写校验 / 生成失效」这类语义改动,
 * 纯 C + 私有 netlink, 可以直接交叉编译成 arm64 静态 ELF push 到设备。
 *
 * 编译:
 *   aarch64-linux-gnu-gcc -O2 -Wall -static -o bnkrn_test_ext bnkrn_test_ext.c
 *   NDK: aarch64-linux-android-clang -O2 -o bnkrn_test_ext bnkrn_test_ext.c
 *
 * 用法:
 *   bnkrn_test_ext diag [verbose]
 *   bnkrn_test_ext auth <token>
 *   bnkrn_test_ext hidecfg [max_files max_pids]
 *   bnkrn_test_ext writeprobe <pid> <addr>           试写一段, 看 errno 分类
 *   bnkrn_test_ext batch <pid> <addr> <size>         批量写 + 每项状态
 *   bnkrn_test_ext snap <pid> <start> <bytes> <wait_s>   页 hash 快照 + 等待 + diff
 *   bnkrn_test_ext ptrscan <pid> <target_hex> [span]
 *   bnkrn_test_ext bpcond <pid> <index> <reg> <value>  条件: X<reg> == value 才改写
 *   bnkrn_test_ext flush
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <linux/netlink.h>

#define BNKRN_OP_BASE   0x574E0000u
#define BNKRN_NL_MAGIC  0x574E4C31u
#ifndef BNKRN_NL_UNIT
#define BNKRN_NL_UNIT   29
#endif

enum {
    OP_BIND           = BNKRN_OP_BASE + 0x01,
    OP_UNBIND         = BNKRN_OP_BASE + 0x02,
    OP_WRITE_MEM      = BNKRN_OP_BASE + 0x04,
    OP_SNAP_CREATE    = BNKRN_OP_BASE + 0x60,
    OP_SNAP_TAKE      = BNKRN_OP_BASE + 0x61,
    OP_SNAP_DIFF      = BNKRN_OP_BASE + 0x62,
    OP_SNAP_DESTROY   = BNKRN_OP_BASE + 0x63,
    OP_SNAP_INFO      = BNKRN_OP_BASE + 0x64,
    OP_PTRSCAN_START  = BNKRN_OP_BASE + 0x65,
    OP_PTRSCAN_GET    = BNKRN_OP_BASE + 0x66,
    OP_PTRSCAN_STOP   = BNKRN_OP_BASE + 0x67,
    OP_DIAG           = BNKRN_OP_BASE + 0x68,
    OP_DIAG_TRACE     = BNKRN_OP_BASE + 0x69,
    OP_AUTH           = BNKRN_OP_BASE + 0x6A,
    OP_HIDE_CFG       = BNKRN_OP_BASE + 0x6B,
    OP_WRITE_BATCH_EX = BNKRN_OP_BASE + 0x6C,
    OP_BP_COND        = BNKRN_OP_BASE + 0x6D,
    OP_CACHE_FLUSH    = BNKRN_OP_BASE + 0x6E,
    OP_DIAG_DUMP      = BNKRN_OP_BASE + 0x6F,
};

/* ---------- 协议结构 (与 kernel/comm.h 逐字段一致) ---------- */

typedef struct {
    uint32_t magic;
    uint32_t op;
    uint64_t arg;
    int64_t  result;
} BNKRN_NL_MSG;

typedef struct {
    pid_t   pid;
    uintptr_t addr;
    void   *buffer;
    size_t  size;
} COPY_MEMORY;

typedef struct {
    uintptr_t addr;
    size_t size;
    void *buffer;
    int32_t status;
    uint32_t pad;
} BATCH_ITEM_EX;

typedef struct {
    uint32_t count, ok_count, fail_count, pad;
    BATCH_ITEM_EX items[];
} BATCH_EX_REQUEST;

#define BNKRN_SNAP_MODE_LIST     0u
#define BNKRN_SNAP_MODE_PAGEHASH 1u
#define BNKRN_SNAP_DIFF_MAX      8192

typedef struct {
    uint32_t pid, mode, value_size, pad;
    uint64_t start, end, addrs;
    uint32_t addr_count;
    int32_t  handle;
    uint32_t entry_count, errors;
} SNAP_CREATE_REQUEST;

typedef struct {
    uint64_t addr, old_v, new_v;
} SNAP_DIFF_RECORD;

typedef struct {
    int32_t handle;
    uint32_t pad;
    uint64_t records;
    uint32_t capacity, changed, count, truncated;
} SNAP_DIFF_REQUEST;

typedef struct {
    int32_t handle;
    uint32_t mode, pid, value_size;
    uint64_t start, end;
    uint32_t entries, capacity, changed, truncated, errors, pad;
    uint64_t created_ms;
} SNAP_INFO;

#define BNKRN_PTRSCAN_F_EXACT    0x1u
#define BNKRN_PTRSCAN_F_RANGE    0x2u
#define BNKRN_PTRSCAN_F_ALL_VMA  0x4u
#define BNKRN_PTRSCAN_MAX_RESULTS 4096

typedef struct {
    uint32_t state, count, max_results, truncated;
    uint64_t target, bytes_scanned, total_bytes, errors;
    int32_t err;
    uint32_t pad;
} PTRSCAN_STATUS;

typedef struct {
    uint32_t pid, flags;
    uint64_t target, span, start, end;
    uint32_t max_results, pad;
} PTRSCAN_START_REQUEST;

typedef struct {
    uint32_t start_index, capacity;
    uint64_t results;
    uint32_t count, pad;
    PTRSCAN_STATUS status;
} PTRSCAN_GET_REQUEST;

#define BNKRN_DIAG_OPS      256
#define BNKRN_DIAG_WARN_MAX 32
#define BNKRN_DIAG_TAG_MAX  16
#define BNKRN_DIAG_CNT_MAX  16

typedef struct {
    uint32_t op, pad;
    uint64_t ok, err, ns_sum, ns_max;
} BNKRN_DIAG_OPSTAT;

typedef struct {
    uint64_t ts_ms;
    uint32_t code, pad;
    uint64_t v1;
    char tag[BNKRN_DIAG_TAG_MAX];
} BNKRN_DIAG_WARN;

typedef struct {
    uint32_t version, verbose;
    uint64_t uptime_ms, ops_total, ops_err;
    uint64_t cnt[BNKRN_DIAG_CNT_MAX];
    uint64_t tr_gen;
    uint32_t op_count, warn_count;
    BNKRN_DIAG_OPSTAT ops[BNKRN_DIAG_OPS];
    BNKRN_DIAG_WARN   warns[BNKRN_DIAG_WARN_MAX];
    uint64_t map_reads, map_hits, map_misses, map_evicts, map_cached;
    uint64_t tr_hits, tr_misses;
} BNKRN_DIAG;

typedef struct {
    uint32_t cmd, verbose;
    BNKRN_DIAG diag;
} BNKRN_DIAG_REQUEST;

typedef struct {
    uint64_t ts_ns, a1;
    uint32_t op;
    int32_t ret;
} BNKRN_TRACE_ENTRY;

typedef struct {
    uint32_t cursor, capacity, count, dropped;
    uint64_t seq, entries;
} BNKRN_TRACE_REQUEST;

typedef struct {
    uint32_t max_files, max_pids, cur_files, cur_pids, drops, hooks;
} HIDE_CFG_REQUEST;

#define BNKRN_COND_TARGET_WRPBP   0u
#define BNKRN_COND_TARGET_CLONEBP 1u
#define BNKRN_COND_SRC_REG        0u
#define BNKRN_COND_OP_EQ          0u
#define BNKRN_ACT_REG             0x02u

typedef struct {
    uint32_t target, point_index, enable, hit_mod;
    uint32_t src, reg, op, action;
    uint64_t val, val2, mask, addr;
} BNKRN_BP_COND_REQUEST;

typedef struct {
    uint64_t path;
    uint32_t len, flags;
    uint64_t bytes;
} BNKRN_DIAG_DUMP_REQUEST;

/* ---------- netlink 传输 ---------- */

static int g_fd = -1;
static uint32_t g_seq;

static int nl_open(void)
{
    struct sockaddr_nl sa;
    int fd = socket(AF_NETLINK, SOCK_RAW, BNKRN_NL_UNIT);

    if (fd < 0) {
        perror("socket(AF_NETLINK)");
        return -1;
    }
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        perror("bind");
        close(fd);
        return -1;
    }
    g_fd = fd;
    return 0;
}

static long xfer(unsigned int op, uintptr_t arg)
{
    unsigned char sbuf[NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)];
    unsigned char rbuf[NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)];
    struct nlmsghdr *nlh, *rnlh;
    struct sockaddr_nl sa;
    struct iovec iov;
    struct msghdr msg;
    BNKRN_NL_MSG *m;
    ssize_t n;

    if (g_fd < 0)
        return -EBADF;

    memset(sbuf, 0, sizeof(sbuf));
    nlh = (struct nlmsghdr *)sbuf;
    nlh->nlmsg_len = NLMSG_LENGTH(sizeof(BNKRN_NL_MSG));
    nlh->nlmsg_seq = ++g_seq;

    m = (BNKRN_NL_MSG *)NLMSG_DATA(nlh);
    m->magic = BNKRN_NL_MAGIC;
    m->op = op;
    m->arg = (uint64_t)arg;

    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    iov.iov_base = sbuf;
    iov.iov_len = nlh->nlmsg_len;
    memset(&msg, 0, sizeof(msg));
    msg.msg_name = &sa;
    msg.msg_namelen = sizeof(sa);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;

    if (sendmsg(g_fd, &msg, 0) < 0)
        return -errno;

    n = recv(g_fd, rbuf, sizeof(rbuf), 0);
    if (n < (ssize_t)(NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)))
        return (n < 0) ? -errno : -ETIMEDOUT;

    rnlh = (struct nlmsghdr *)rbuf;
    m = (BNKRN_NL_MSG *)NLMSG_DATA(rnlh);
    if (m->magic != BNKRN_NL_MAGIC)
        return -EBADMSG;
    return (long)m->result;
}

static int bind_pid(pid_t pid)
{
    return (int)xfer(OP_BIND, (uintptr_t)pid);
}

static const char *errname(long r)
{
    switch (-r) {
    case EFAULT: return "EFAULT(地址未映射/跨 VMA)";
    case EACCES: return "EACCES(已映射但 VMA 不可写)";
    case EINVAL: return "EINVAL";
    case EIO:    return "EIO(写后读回不一致)";
    case ENOSPC: return "ENOSPC(超上限)";
    case ENOTCONN: return "ENOTCONN(未 BIND)";
    default:     return "其他";
    }
}

/* ---------- 子命令 ---------- */

static int cmd_diag(int argc, char **argv)
{
    BNKRN_DIAG_REQUEST *req = calloc(1, sizeof(*req));
    long ret;

    if (!req)
        return 1;

    if (argc >= 2) {
        req->cmd = 1;
        req->verbose = (uint32_t)strtoul(argv[1], NULL, 0);
        ret = xfer(OP_DIAG, (uintptr_t)req);
        printf("[*] set verbose=%u -> %ld (当前 %u)\n",
               req->verbose, ret, req->verbose);
        memset(req, 0, sizeof(*req));
    }

    req->cmd = 0;
    ret = xfer(OP_DIAG, (uintptr_t)req);
    if (ret != 0) {
        printf("[-] OP_DIAG = %ld\n", ret);
        free(req);
        return 1;
    }
    printf("=== bnkrn diag v%u verbose=%u uptime=%llums ===\n",
           req->diag.version, req->diag.verbose,
           (unsigned long long)req->diag.uptime_ms);
    printf("ops_total=%llu ops_err=%llu tr_gen=%llu\n",
           (unsigned long long)req->diag.ops_total,
           (unsigned long long)req->diag.ops_err,
           (unsigned long long)req->diag.tr_gen);
    printf("write: ok=%llu rej_unmap=%llu rej_ro=%llu rej_arg=%llu verify_fail=%llu\n",
           (unsigned long long)req->diag.cnt[0],
           (unsigned long long)req->diag.cnt[1],
           (unsigned long long)req->diag.cnt[2],
           (unsigned long long)req->diag.cnt[3],
           (unsigned long long)req->diag.cnt[4]);
    printf("tr_inval=%llu hide_drop=%llu hide_fail=%llu snap_changed=%llu "
           "ptr_hit=%llu bp_act=%llu bp_skip=%llu auth_fail=%llu\n",
           (unsigned long long)req->diag.cnt[5],
           (unsigned long long)req->diag.cnt[6],
           (unsigned long long)req->diag.cnt[7],
           (unsigned long long)req->diag.cnt[9],
           (unsigned long long)req->diag.cnt[10],
           (unsigned long long)req->diag.cnt[11],
           (unsigned long long)req->diag.cnt[12],
           (unsigned long long)req->diag.cnt[13]);
    printf("cache map: reads=%llu hits=%llu misses=%llu evicts=%llu cached=%llu\n",
           (unsigned long long)req->diag.map_reads,
           (unsigned long long)req->diag.map_hits,
           (unsigned long long)req->diag.map_misses,
           (unsigned long long)req->diag.map_evicts,
           (unsigned long long)req->diag.map_cached);
    printf("cache tr : hits=%llu misses=%llu\n",
           (unsigned long long)req->diag.tr_hits,
           (unsigned long long)req->diag.tr_misses);

    for (uint32_t i = 0; i < req->diag.op_count; i++) {
        const BNKRN_DIAG_OPSTAT *s = &req->diag.ops[i];
        uint64_t n = s->ok + s->err;
        printf("  op 0x%08x ok=%llu err=%llu avg_ns=%llu max_ns=%llu\n",
               s->op, (unsigned long long)s->ok, (unsigned long long)s->err,
               (unsigned long long)(n ? s->ns_sum / n : 0),
               (unsigned long long)s->ns_max);
    }
    for (uint32_t i = 0; i < req->diag.warn_count; i++) {
        const BNKRN_DIAG_WARN *w = &req->diag.warns[i];
        printf("  warn ts=%llums tag=%s code=%u v1=%llu\n",
               (unsigned long long)w->ts_ms, w->tag, w->code,
               (unsigned long long)w->v1);
    }
    free(req);
    return 0;
}

static int cmd_trace(void)
{
    BNKRN_TRACE_ENTRY *ents = calloc(512, sizeof(*ents));
    BNKRN_TRACE_REQUEST req;
    long ret;
    uint32_t cursor = 0;

    if (!ents)
        return 1;
    memset(&req, 0, sizeof(req));
    req.capacity = 512;
    req.entries = (uint64_t)(uintptr_t)ents;
    ret = xfer(OP_DIAG_TRACE, (uintptr_t)&req);
    if (ret != 0) {
        printf("[-] OP_DIAG_TRACE = %ld\n", ret);
        free(ents);
        return 1;
    }
    printf("=== trace seq=%llu dropped=%u count=%u ===\n",
           (unsigned long long)req.seq, req.dropped, req.count);
    for (uint32_t i = 0; i < req.count; i++)
        printf("  +%u ts=%llu op=0x%08x ret=%d a1=0x%llx\n", cursor + i,
               (unsigned long long)ents[i].ts_ns, ents[i].op, ents[i].ret,
               (unsigned long long)ents[i].a1);
    free(ents);
    return 0;
}

static int cmd_dump(const char *path)
{
    BNKRN_DIAG_DUMP_REQUEST req;
    long ret;

    memset(&req, 0, sizeof(req));
    req.path = (uint64_t)(uintptr_t)path;
    req.len = path ? (uint32_t)strlen(path) + 1 : 0;
    req.flags = 1;
    ret = xfer(OP_DIAG_DUMP, (uintptr_t)&req);
    printf("[%c] OP_DIAG_DUMP = %ld bytes=%llu\n", ret ? '-' : '+', ret,
           (unsigned long long)req.bytes);
    return ret ? 1 : 0;
}

static int cmd_hidecfg(int argc, char **argv)
{
    HIDE_CFG_REQUEST r;
    long ret;

    memset(&r, 0, sizeof(r));
    if (argc >= 2)
        r.max_files = (uint32_t)strtoul(argv[1], NULL, 0);
    if (argc >= 3)
        r.max_pids = (uint32_t)strtoul(argv[2], NULL, 0);
    ret = xfer(OP_HIDE_CFG, (uintptr_t)&r);
    if (ret != 0) {
        printf("[-] OP_HIDE_CFG = %ld\n", ret);
        return 1;
    }
    printf("[+] max_files=%u cur=%u  max_pids=%u cur=%u  drops=%u hooks=%u\n",
           r.max_files, r.cur_files, r.max_pids, r.cur_pids, r.drops, r.hooks);
    return 0;
}

static int cmd_writeprobe(pid_t pid, const char *hexaddr)
{
    uintptr_t addr = (uintptr_t)strtoull(hexaddr, NULL, 0);
    COPY_MEMORY cm;
    uint32_t val = 0;
    long ret;

    memset(&cm, 0, sizeof(cm));
    cm.pid = pid;
    cm.addr = addr;
    cm.buffer = &val;
    cm.size = sizeof(val);

    ret = xfer(OP_WRITE_MEM, (uintptr_t)&cm);
    if (ret == 0)
        printf("[+] 写入成功 addr=0x%llx\n", (unsigned long long)addr);
    else
        printf("[-] 写入失败 addr=0x%llx ret=%ld %s\n",
               (unsigned long long)addr, ret, errname(ret));
    return ret ? 1 : 0;
}

static int cmd_batch(pid_t pid, const char *hexaddr, size_t size)
{
    size_t total = sizeof(BATCH_EX_REQUEST) + 2 * sizeof(BATCH_ITEM_EX);
    BATCH_EX_REQUEST *req = calloc(1, total);
    uintptr_t addr = (uintptr_t)strtoull(hexaddr, NULL, 0);
    unsigned char *buf = calloc(1, size);
    long ret;

    (void)pid;
    if (!req || !buf)
        return 1;

    req->count = 2;
    req->items[0].addr = addr;
    req->items[0].size = size;
    req->items[0].buffer = buf;
    req->items[1].addr = 0x10;          /* 故意给一个未映射地址 */
    req->items[1].size = size;
    req->items[1].buffer = buf;

    ret = xfer(OP_WRITE_BATCH_EX, (uintptr_t)req);
    printf("[%c] OP_WRITE_BATCH_EX = %ld ok=%u fail=%u\n", ret ? '-' : '+',
           ret, req->ok_count, req->fail_count);
    for (uint32_t i = 0; i < req->count; i++)
        printf("    item[%u] status=%d %s\n", i, req->items[i].status,
               req->items[i].status ? errname(req->items[i].status) : "OK");

    free(buf);
    free(req);
    return ret ? 1 : 0;
}

static int cmd_snap(pid_t pid, const char *start_s, uint64_t bytes, unsigned wait_s)
{
    SNAP_CREATE_REQUEST cr;
    SNAP_DIFF_REQUEST dr;
    SNAP_DIFF_RECORD *recs;
    uint64_t start = strtoull(start_s, NULL, 0);
    long ret;

    memset(&cr, 0, sizeof(cr));
    cr.pid = (uint32_t)pid;
    cr.mode = BNKRN_SNAP_MODE_PAGEHASH;
    cr.start = start;
    cr.end = start + bytes;
    cr.handle = -1;
    ret = xfer(OP_SNAP_CREATE, (uintptr_t)&cr);
    if (ret != 0) {
        printf("[-] OP_SNAP_CREATE = %ld\n", ret);
        return 1;
    }
    printf("[+] 快照 handle=%d entries=%u errors=%u (%.1f MiB)\n",
           cr.handle, cr.entry_count, cr.errors,
           (double)bytes / (1024.0 * 1024.0));

    printf("    等 %u 秒 (这段时间里让目标进程动起来)...\n", wait_s);
    sleep(wait_s);

    recs = calloc(BNKRN_SNAP_DIFF_MAX, sizeof(*recs));
    if (!recs)
        return 1;
    memset(&dr, 0, sizeof(dr));
    dr.handle = cr.handle;
    dr.records = (uint64_t)(uintptr_t)recs;
    dr.capacity = BNKRN_SNAP_DIFF_MAX;

    ret = xfer(OP_SNAP_DIFF, (uintptr_t)&dr);
    if (ret != 0) {
        printf("[-] OP_SNAP_DIFF = %ld\n", ret);
    } else {
        printf("[+] diff: changed=%u 回填=%u 截断=%u\n",
               dr.changed, dr.count, dr.truncated);
        for (uint32_t i = 0; i < dr.count && i < 32; i++)
            printf("    page=0x%llx  old=%016llx new=%016llx\n",
                   (unsigned long long)recs[i].addr,
                   (unsigned long long)recs[i].old_v,
                   (unsigned long long)recs[i].new_v);
    }

    xfer(OP_SNAP_DESTROY, (uintptr_t)&cr.handle);
    free(recs);
    return ret ? 1 : 0;
}

static int cmd_ptrscan(pid_t pid, const char *target_s, uint64_t span)
{
    PTRSCAN_START_REQUEST sr;
    int ret;

    memset(&sr, 0, sizeof(sr));
    sr.pid = (uint32_t)pid;
    sr.flags = span ? BNKRN_PTRSCAN_F_RANGE : BNKRN_PTRSCAN_F_EXACT;
    sr.flags |= BNKRN_PTRSCAN_F_ALL_VMA;      /* 没给范围就扫全部 VMA */
    sr.target = strtoull(target_s, NULL, 0);
    sr.span = span ? span : 1;
    sr.max_results = BNKRN_PTRSCAN_MAX_RESULTS;

    ret = (int)xfer(OP_PTRSCAN_START, (uintptr_t)&sr);
    if (ret != 0) {
        printf("[-] OP_PTRSCAN_START = %d (%s)\n", ret, errname(ret));
        return 1;
    }

    for (int i = 0; i < 60; i++) {
        uint64_t *buf = calloc(BNKRN_PTRSCAN_MAX_RESULTS, sizeof(uint64_t));
        PTRSCAN_GET_REQUEST gr;

        if (!buf)
            return 1;
        memset(&gr, 0, sizeof(gr));
        gr.capacity = BNKRN_PTRSCAN_MAX_RESULTS;
        gr.results = (uint64_t)(uintptr_t)buf;
        ret = (int)xfer(OP_PTRSCAN_GET, (uintptr_t)&gr);
        if (ret != 0) {
            printf("[-] OP_PTRSCAN_GET = %d\n", ret);
            free(buf);
            return 1;
        }
        printf("    state=%u 扫描=%llu/%llu KiB 结果=%u\n", gr.status.state,
               (unsigned long long)(gr.status.bytes_scanned >> 10),
               (unsigned long long)(gr.status.total_bytes >> 10),
               gr.status.count);
        if (gr.status.count && gr.count) {
            for (uint32_t k = 0; k < gr.count && k < 64; k++)
                printf("      0x%llx\n", (unsigned long long)buf[k]);
        }
        if (gr.status.state != 1 /* RUNNING */) {
            free(buf);
            break;
        }
        free(buf);
        usleep(200 * 1000);
    }
    return 0;
}

static int cmd_bpcond(pid_t pid, const char *idx_s, const char *reg_s, const char *val_s)
{
    BNKRN_BP_COND_REQUEST c;
    long ret;

    (void)pid;
    memset(&c, 0, sizeof(c));
    c.target = BNKRN_COND_TARGET_WRPBP;
    c.point_index = (uint32_t)strtoul(idx_s, NULL, 0);
    c.enable = 1;
    c.hit_mod = 1;
    c.src = BNKRN_COND_SRC_REG;
    c.reg = (uint32_t)strtoul(reg_s, NULL, 0);
    c.op = BNKRN_COND_OP_EQ;
    c.action = BNKRN_ACT_REG;
    c.val = strtoull(val_s, NULL, 0);

    ret = xfer(OP_BP_COND, (uintptr_t)&c);
    printf("[%c] OP_BP_COND (wrpbp slot=%u, x%u == 0x%llx 才改寄存器) = %ld\n",
           ret ? '-' : '+', c.point_index, c.reg,
           (unsigned long long)c.val, ret);
    return ret ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("用法: %s <diag|trace|dump|auth|hidecfg|writeprobe|batch|snap|ptrscan|bpcond|flush> ...\n",
               argv[0]);
        return 1;
    }
    if (nl_open() != 0)
        return 1;

    if (!strcmp(argv[1], "diag"))
        return cmd_diag(argc - 2, argv + 2);
    if (!strcmp(argv[1], "trace"))
        return cmd_trace();
    if (!strcmp(argv[1], "dump"))
        return cmd_dump(argc >= 3 ? argv[2] : NULL);
    if (!strcmp(argv[1], "auth")) {
        long ret = xfer(OP_AUTH, (uintptr_t)strtoull(argv[2], NULL, 0));
        printf("[%c] OP_AUTH = %ld\n", ret ? '-' : '+', ret);
        return ret ? 1 : 0;
    }
    if (!strcmp(argv[1], "hidecfg"))
        return cmd_hidecfg(argc - 2, argv + 2);
    if (!strcmp(argv[1], "flush")) {
        long ret = xfer(OP_CACHE_FLUSH, 0x3);
        printf("[%c] OP_CACHE_FLUSH(TR|MAP) = %ld\n", ret ? '-' : '+', ret);
        return ret ? 1 : 0;
    }

    if (argc < 4) {
        printf("这个子命令需要 <pid> <addr> ...\n");
        return 1;
    }
    {
        pid_t pid = (pid_t)atoi(argv[2]);
        int br = bind_pid(pid);

        if (br != 0) {
            printf("[-] BIND %d = %d\n", pid, br);
            return 1;
        }
        printf("[+] BIND %d ok\n", pid);

        if (!strcmp(argv[1], "writeprobe"))
            return cmd_writeprobe(pid, argv[3]);
        if (!strcmp(argv[1], "batch")) {
            if (argc < 5) {
                printf("用法: %s batch <pid> <addr> <size>\n", argv[0]);
                return 1;
            }
            return cmd_batch(pid, argv[3], (size_t)strtoul(argv[4], NULL, 0));
        }
        if (!strcmp(argv[1], "snap"))
            return cmd_snap(pid, argv[3], strtoull(argv[4], NULL, 0),
                            argc >= 6 ? (unsigned)atoi(argv[5]) : 3);
        if (!strcmp(argv[1], "ptrscan"))
            return cmd_ptrscan(pid, argv[3], argc >= 5 ? strtoull(argv[4], NULL, 0) : 0);
        if (!strcmp(argv[1], "bpcond"))
            return cmd_bpcond(pid, argv[3], argc >= 5 ? argv[4] : "0",
                              argc >= 6 ? argv[5] : "0");
    }
    printf("未知子命令 %s\n", argv[1]);
    return 1;
}
