/*
 * bnkrn_diag.c — 诊断旁路 (见 bnkrn_diag.h 的说明)
 *
 * 设计取舍:
 *   1. 计数全 atomic64, 读路径零锁; 只有 trace / warn 环用一把 spinlock。
 *   2. 任何输出都不走 printk —— hide_driver=1 时 dmesg 本身就是被隐藏的
 *      面, 往里面写日志等于给检测方留特征串。
 *   3. 落盘用 bnkrn_kallsyms_lookup_name 运行期解析 kernel_write:
 *      编译期不产生 CRC 引用, GKI 白名单里没有它也能用; 解析不到就回
 *      -EOPNOTSUPP, 不影响其它 op。
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/string.h>
#include <linux/atomic.h>
#include <linux/spinlock.h>
#include <linux/jiffies.h>
#include <linux/time.h>
#include <linux/time64.h>
#include <linux/ktime.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>
#include <linux/mm.h>
#include <linux/fs.h>
#include <linux/fcntl.h>
#include <linux/namei.h>
#include <linux/err.h>

#include "comm.h"
#include "bnkrn_diag.h"
#include "memory.h"
#include "sym.h"

#define BNKRN_DIAG_TRACE_MAX 512
#define BNKRN_DIAG_DUMP_SZ   (160 * 1024)

struct bnkrn_opstat
{
	atomic64_t ok;
	atomic64_t err;
	atomic64_t ns_sum;
	atomic64_t ns_max;
};

struct bnkrn_warn_slot
{
	u64 ts_ns;
	u64 v1;
	u32 code;
	u32 seq;
	char tag[BNKRN_DIAG_TAG_MAX];
};

struct bnkrn_trace_slot
{
	u64 ts_ns;
	u64 a1;
	u32 op;
	s32 ret;
};

static struct bnkrn_opstat g_ops[BNKRN_DIAG_OPS];
static atomic64_t g_cnt[BNKRN_DIAG_CNT_MAX];
static atomic64_t g_ops_total = ATOMIC64_INIT(0);
static atomic64_t g_ops_err = ATOMIC64_INIT(0);

static u64 g_boot_ns;
static int g_verbose = 1;

static struct bnkrn_warn_slot g_warns[BNKRN_DIAG_WARN_MAX];
static DEFINE_SPINLOCK(g_warn_lock);
static u32 g_warn_head;
static u32 g_warn_count;

static struct bnkrn_trace_slot g_trace[BNKRN_DIAG_TRACE_MAX];
static DEFINE_SPINLOCK(g_trace_lock);
static u32 g_trace_head;
static u64 g_trace_total;

static int diag_verbose = 1;
module_param(diag_verbose, int, 0644);
MODULE_PARM_DESC(diag_verbose, "0=只回累计计数 1=另记失败/告警(默认) 2=全量 trace");

static char *diag_path = "/data/local/tmp/bnkrn_trace";
module_param(diag_path, charp, 0644);
MODULE_PARM_DESC(diag_path, "OP_DIAG_DUMP 的默认落盘路径");

/* ------------------------------------------------------------------ */

u64 bnkrndiag_now(void)
{
	return ktime_get_mono_fast_ns();
}

void bnkrndiag_init(void)
{
	int i;

	g_boot_ns = bnkrndiag_now();
	g_verbose = (diag_verbose < 0) ? 0 : (diag_verbose > 2 ? 2 : diag_verbose);

	for (i = 0; i < BNKRN_DIAG_OPS; i++) {
		atomic64_set(&g_ops[i].ok, 0);
		atomic64_set(&g_ops[i].err, 0);
		atomic64_set(&g_ops[i].ns_sum, 0);
		atomic64_set(&g_ops[i].ns_max, 0);
	}
	for (i = 0; i < BNKRN_DIAG_CNT_MAX; i++)
		atomic64_set(&g_cnt[i], 0);
	atomic64_set(&g_ops_total, 0);
	atomic64_set(&g_ops_err, 0);

	spin_lock_init(&g_warn_lock);
	spin_lock_init(&g_trace_lock);
	g_warn_head = 0;
	g_warn_count = 0;
	g_trace_head = 0;
	g_trace_total = 0;

	memset(g_warns, 0, sizeof(g_warns));
	memset(g_trace, 0, sizeof(g_trace));

	/* 计数下标直接用 comm.h 的 BNKRN_CNT_*, 两边同一份定义, 不会错位;
	 * 这里只需要保证「计数值域不超过协议里给的数组长度」。 */
	BUILD_BUG_ON(BNKRN_CNT_RESERVED >= BNKRN_DIAG_CNT_MAX);
}

void bnkrndiag_exit(void)
{
	/* 全是静态内存, 无需释放; 这里只把 trace 环清掉避免卸载后残留特征 */
	memset(g_trace, 0, sizeof(g_trace));
	memset(g_warns, 0, sizeof(g_warns));
}

static void bnkrndiag_trace_add(u32 op, long ret, u64 ts, unsigned long arg)
{
	struct bnkrn_trace_slot *s;
	unsigned long flags;

	spin_lock_irqsave(&g_trace_lock, flags);
	s = &g_trace[g_trace_head];
	s->ts_ns = ts;
	s->a1 = (u64)arg;
	s->op = op;
	s->ret = (s32)ret;
	g_trace_head = (g_trace_head + 1) % BNKRN_DIAG_TRACE_MAX;
	g_trace_total++;
	spin_unlock_irqrestore(&g_trace_lock, flags);
}

void bnkrndiag_op(u32 op, long ret, u64 ns, unsigned long arg)
{
	struct bnkrn_opstat *st;
	u32 idx = op & 0xFFu;
	u64 old;

	if (idx >= BNKRN_DIAG_OPS)
		return;

	st = &g_ops[idx];
	if (ret == 0) {
		atomic64_inc(&st->ok);
	} else {
		atomic64_inc(&st->err);
		atomic64_inc(&g_ops_err);
	}
	atomic64_inc(&g_ops_total);

	if (ns) {
		atomic64_add((s64)ns, &st->ns_sum);
		old = (u64)atomic64_read(&st->ns_max);
		while (ns > old &&
		       (u64)atomic64_cmpxchg(&st->ns_max, (s64)old, (s64)ns) != old)
			old = (u64)atomic64_read(&st->ns_max);
	}

	if (g_verbose >= 2 || ret != 0)
		bnkrndiag_trace_add(op, ret, bnkrndiag_now(), arg);
}

void bnkrndiag_cnt(u32 c, u64 n)
{
	if (c >= BNKRN_DIAG_CNT_MAX)
		return;
	atomic64_add((s64)n, &g_cnt[c]);
}

u64 bnkrndiag_cnt_get(u32 c)
{
	if (c >= BNKRN_DIAG_CNT_MAX)
		return 0;
	return (u64)atomic64_read(&g_cnt[c]);
}

void bnkrndiag_warn(const char *tag, u32 code, u64 v1)
{
	struct bnkrn_warn_slot *s;
	unsigned long flags;

	spin_lock_irqsave(&g_warn_lock, flags);
	s = &g_warns[g_warn_head];
	memset(s, 0, sizeof(*s));
	s->ts_ns = bnkrndiag_now();
	s->code = code;
	s->v1 = v1;
	s->seq = g_warn_count + 1;
	if (tag) {
		strncpy(s->tag, tag, BNKRN_DIAG_TAG_MAX - 1);
		s->tag[BNKRN_DIAG_TAG_MAX - 1] = '\0';
	}
	g_warn_head = (g_warn_head + 1) % BNKRN_DIAG_WARN_MAX;
	g_warn_count++;
	spin_unlock_irqrestore(&g_warn_lock, flags);
}

int bnkrndiag_verbose(void)
{
	return READ_ONCE(g_verbose);
}

int bnkrndiag_set_verbose(u32 v)
{
	if (v > 2)
		return -EINVAL;
	WRITE_ONCE(g_verbose, (int)v);
	return 0;
}

/* ---- 填 BNKRN_DIAG ---- */
int bnkrndiag_get(BNKRN_DIAG *out)
{
	unsigned long flags;
	u32 i, n = 0, total, oldest;
	u64 now = bnkrndiag_now();

	if (!out)
		return -EINVAL;

	memset(out, 0, sizeof(*out));
	out->version = BNKRN_DIAG_VERSION;
	out->verbose = (u32)READ_ONCE(g_verbose);
	out->uptime_ms = (now > g_boot_ns) ? (now - g_boot_ns) / NSEC_PER_MSEC : 0;
	out->ops_total = (u64)atomic64_read(&g_ops_total);
	out->ops_err = (u64)atomic64_read(&g_ops_err);
	out->tr_gen = bnkrn_tr_gen_get();

	for (i = 0; i < BNKRN_DIAG_CNT_MAX; i++)
		out->cnt[i] = (u64)atomic64_read(&g_cnt[i]);

	/* 只回「有动静」的 op, 省得用户态翻 256 行全 0 */
	for (i = 0; i < BNKRN_DIAG_OPS && n < BNKRN_DIAG_OPS; i++) {
		u64 ok = (u64)atomic64_read(&g_ops[i].ok);
		u64 err = (u64)atomic64_read(&g_ops[i].err);

		if (!ok && !err)
			continue;
		out->ops[n].op = BNKRN_OP_BASE + i;
		out->ops[n].ok = ok;
		out->ops[n].err = err;
		out->ops[n].ns_sum = (u64)atomic64_read(&g_ops[i].ns_sum);
		out->ops[n].ns_max = (u64)atomic64_read(&g_ops[i].ns_max);
		n++;
	}
	out->op_count = n;

	spin_lock_irqsave(&g_warn_lock, flags);
	total = g_warn_count;
	if (total > BNKRN_DIAG_WARN_MAX)
		out->warn_count = BNKRN_DIAG_WARN_MAX;
	else
		out->warn_count = total;
	oldest = (g_warn_head + BNKRN_DIAG_WARN_MAX - out->warn_count) % BNKRN_DIAG_WARN_MAX;
	for (i = 0; i < out->warn_count; i++) {
		struct bnkrn_warn_slot *s = &g_warns[(oldest + i) % BNKRN_DIAG_WARN_MAX];

		out->warns[i].ts_ms = (s->ts_ns > g_boot_ns) ?
				      (s->ts_ns - g_boot_ns) / NSEC_PER_MSEC : 0;
		out->warns[i].code = s->code;
		out->warns[i].v1 = s->v1;
		memcpy(out->warns[i].tag, s->tag, BNKRN_DIAG_TAG_MAX);
		out->warns[i].tag[BNKRN_DIAG_TAG_MAX - 1] = '\0';
	}
	spin_unlock_irqrestore(&g_warn_lock, flags);

	/* 缓存命中率: 直接复用 OP_STATS 的同一份计数, 不再单独累计 */
	{
		struct bnkrn_map_stats ms;

		memset(&ms, 0, sizeof(ms));
		bnkrn_map_cache_get_stats(&ms);
		out->map_reads = ms.reads;
		out->map_hits = ms.hits;
		out->map_misses = ms.misses;
		out->map_evicts = ms.evicts;
		out->map_cached = ms.cached;
		out->tr_hits = ms.tr_hits;
		out->tr_misses = ms.tr_misses;
	}

	return 0;
}

/* ---- OP_DIAG ---- */
long bnkrndiag_ctrl(unsigned long arg)
{
	BNKRN_DIAG_REQUEST *req;
	long ret = 0;

	if (!arg)
		return -EINVAL;

	req = kvzalloc(sizeof(*req), GFP_KERNEL);
	if (!req)
		return -ENOMEM;

	if (copy_from_user(req, (void __user *)arg, sizeof(*req))) {
		kvfree(req);
		return -EFAULT;
	}

	if (req->cmd == 1) {
		ret = bnkrndiag_set_verbose(req->verbose);
		req->verbose = (u32)bnkrndiag_verbose();
	} else if (req->cmd == 0) {
		ret = bnkrndiag_get(&req->diag);
		if (ret == 0)
			req->verbose = (u32)bnkrndiag_verbose();
	} else {
		ret = -EINVAL;
	}

	if (ret == 0 && copy_to_user((void __user *)arg, req, sizeof(*req)))
		ret = -EFAULT;

	kvfree(req);
	return ret;
}

/* ---- OP_DIAG_TRACE ---- */
long bnkrndiag_trace(unsigned long arg)
{
	BNKRN_TRACE_REQUEST req;
	BNKRN_TRACE_ENTRY *ents = NULL;
	unsigned long flags;
	u32 cap, total, start, i;
	u64 oldest_seq;

	if (!arg)
		return -EINVAL;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;
	if (!req.entries || req.capacity == 0)
		return -EINVAL;

	cap = min_t(u32, req.capacity, BNKRN_DIAG_TRACE_MAX);
	ents = kvcalloc(cap, sizeof(*ents), GFP_KERNEL);
	if (!ents)
		return -ENOMEM;

	spin_lock_irqsave(&g_trace_lock, flags);
	total = (g_trace_total > BNKRN_DIAG_TRACE_MAX) ?
		BNKRN_DIAG_TRACE_MAX : (u32)g_trace_total;
	/* 环里最老一条的全局序号 */
	oldest_seq = g_trace_total - total;
	start = (u32)((req.cursor > oldest_seq) ? req.cursor - oldest_seq : 0);

	req.dropped = (u32)((g_trace_total > total) ? (g_trace_total - total) : 0);
	req.seq = g_trace_total;
	req.count = 0;

	for (i = start; i < total && req.count < cap; i++) {
		u32 ring_idx = (g_trace_head + BNKRN_DIAG_TRACE_MAX - total + i) %
			       BNKRN_DIAG_TRACE_MAX;
		struct bnkrn_trace_slot *s = &g_trace[ring_idx];

		ents[req.count].ts_ns = s->ts_ns;
		ents[req.count].a1 = s->a1;
		ents[req.count].op = s->op;
		ents[req.count].ret = s->ret;
		req.count++;
	}
	spin_unlock_irqrestore(&g_trace_lock, flags);

	if (req.count && copy_to_user((void __user *)req.entries, ents,
				      (size_t)req.count * sizeof(*ents))) {
		kvfree(ents);
		return -EFAULT;
	}
	kvfree(ents);

	if (copy_to_user((void __user *)arg, &req, sizeof(req)))
		return -EFAULT;
	return 0;
}

/* ---- OP_DIAG_DUMP ---- */

typedef ssize_t (*bnkrn_kw_fn)(struct file *, const void *, size_t, loff_t *);

static bnkrn_kw_fn g_kw_fn;
static bool g_kw_probed;

static bnkrn_kw_fn bnkrn_kw_get(void)
{
	unsigned long a;

	if (g_kw_probed)
		return g_kw_fn;
	g_kw_probed = true;
	a = bnkrn_kallsyms_lookup_name("kernel_write");
	if (a)
		g_kw_fn = (bnkrn_kw_fn)a;
	return g_kw_fn;
}

long bnkrndiag_dump(unsigned long arg)
{
	BNKRN_DIAG_DUMP_REQUEST req;
	BNKRN_DIAG *diag = NULL;
	char *buf = NULL;
	char path[BNKRN_DIAG_DUMP_PATH_MAX];
	struct file *f;
	loff_t pos = 0;
	bnkrn_kw_fn kw;
	size_t left, off = 0;
	long ret = 0;

	if (!arg)
		return -EINVAL;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;

	memset(path, 0, sizeof(path));
	if (req.path) {
		u32 n = req.len ? min_t(u32, req.len, sizeof(path) - 1) :
				  (u32)(sizeof(path) - 1);

		if (copy_from_user(path, (void __user *)req.path, n))
			return -EFAULT;
		path[sizeof(path) - 1] = '\0';
	}
	if (!path[0]) {
		if (!diag_path || !diag_path[0])
			return -EINVAL;
		strncpy(path, diag_path, sizeof(path) - 1);
		path[sizeof(path) - 1] = '\0';
	}

	kw = bnkrn_kw_get();
	if (!kw) {
		/* kernel_write 解析不到: 明确报告, 不假装写成功 */
		bnkrndiag_warn("dump", EOPNOTSUPP, 0);
		return -EOPNOTSUPP;
	}

	diag = kvzalloc(sizeof(*diag), GFP_KERNEL);
	buf = kvzalloc(BNKRN_DIAG_DUMP_SZ, GFP_KERNEL);
	if (!diag || !buf) {
		ret = -ENOMEM;
		goto out;
	}

	ret = bnkrndiag_get(diag);
	if (ret)
		goto out;

	left = BNKRN_DIAG_DUMP_SZ;
#define DUMP(...) do {							\
	int _n = scnprintf(buf + off, left, __VA_ARGS__);		\
	if (_n > 0) {							\
		off += (size_t)_n;					\
		left = (off < BNKRN_DIAG_DUMP_SZ) ?			\
			(BNKRN_DIAG_DUMP_SZ - off) : 0;			\
	}								\
} while (0)

	DUMP("# bnkrn diag v%u verbose=%u uptime_ms=%llu\n",
	     diag->version, diag->verbose, (unsigned long long)diag->uptime_ms);
	DUMP("ops_total=%llu ops_err=%llu tr_gen=%llu\n",
	     (unsigned long long)diag->ops_total,
	     (unsigned long long)diag->ops_err,
	     (unsigned long long)diag->tr_gen);
	DUMP("cache map reads=%llu hits=%llu misses=%llu evicts=%llu cached=%llu\n",
	     (unsigned long long)diag->map_reads,
	     (unsigned long long)diag->map_hits,
	     (unsigned long long)diag->map_misses,
	     (unsigned long long)diag->map_evicts,
	     (unsigned long long)diag->map_cached);
	DUMP("cache tr  hits=%llu misses=%llu\n",
	     (unsigned long long)diag->tr_hits,
	     (unsigned long long)diag->tr_misses);
	DUMP("cnt write_ok=%llu rej_unmap=%llu rej_ro=%llu rej_arg=%llu "
	     "verify_fail=%llu tr_inval=%llu hide_drop=%llu hide_fail=%llu "
	     "map_evict=%llu snap_changed=%llu ptr_hit=%llu bp_act=%llu "
	     "bp_skip=%llu auth_fail=%llu\n",
	     (unsigned long long)diag->cnt[BNKRN_CNT_WRITE_OK],
	     (unsigned long long)diag->cnt[BNKRN_CNT_WRITE_REJ_UNMAP],
	     (unsigned long long)diag->cnt[BNKRN_CNT_WRITE_REJ_RO],
	     (unsigned long long)diag->cnt[BNKRN_CNT_WRITE_REJ_ARG],
	     (unsigned long long)diag->cnt[BNKRN_CNT_WRITE_VERIFY_FAIL],
	     (unsigned long long)diag->cnt[BNKRN_CNT_TR_INVAL],
	     (unsigned long long)diag->cnt[BNKRN_CNT_HIDE_DROP],
	     (unsigned long long)diag->cnt[BNKRN_CNT_HIDE_FAIL],
	     (unsigned long long)diag->cnt[BNKRN_CNT_MAP_EVICT],
	     (unsigned long long)diag->cnt[BNKRN_CNT_SNAP_CHANGED],
	     (unsigned long long)diag->cnt[BNKRN_CNT_PTR_HIT],
	     (unsigned long long)diag->cnt[BNKRN_CNT_BP_ACT],
	     (unsigned long long)diag->cnt[BNKRN_CNT_BP_SKIP],
	     (unsigned long long)diag->cnt[BNKRN_CNT_AUTH_FAIL]);

	{
		u32 i;

		for (i = 0; i < diag->op_count; i++) {
			u64 cnt = diag->ops[i].ok + diag->ops[i].err;
			u64 avg = cnt ? diag->ops[i].ns_sum / cnt : 0;

			DUMP("op 0x%08x ok=%llu err=%llu avg_ns=%llu max_ns=%llu\n",
			     diag->ops[i].op,
			     (unsigned long long)diag->ops[i].ok,
			     (unsigned long long)diag->ops[i].err,
			     (unsigned long long)avg,
			     (unsigned long long)diag->ops[i].ns_max);
		}
		for (i = 0; i < diag->warn_count; i++)
			DUMP("warn ts_ms=%llu tag=%s code=%u v1=%llu\n",
			     (unsigned long long)diag->warns[i].ts_ms,
			     diag->warns[i].tag,
			     diag->warns[i].code,
			     (unsigned long long)diag->warns[i].v1);
	}
#undef DUMP

	f = bnkrn_filp_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (IS_ERR(f)) {
		ret = PTR_ERR(f);
		goto out;
	}
	ret = (long)kw(f, buf, off, &pos);
	filp_close(f, NULL);
	if (ret < 0)
		goto out;
	req.bytes = (u64)ret;
	ret = 0;

	if (copy_to_user((void __user *)arg, &req, sizeof(req)))
		ret = -EFAULT;

out:
	kvfree(diag);
	kvfree(buf);
	return ret;
}
