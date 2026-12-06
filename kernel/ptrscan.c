/*
 * ptrscan.c — 指针反查扫描器 (见 ptrscan.h)
 *
 * 扫描循环的边界条件都在这里写明:
 *   - 每个 VMA 单独处理, 读失败 (VMA 中途被 munmap) 只丢这个 VMA, 不中断
 *     整个扫描, 结果里 errors 会加一。
 *   - 结果满了 (max_results) 就置 truncated 并提前结束: 指针链追到 4000 个
 *     候选已经没有意义, 说明目标值太常见 (比如 0 附近的小整数)。
 *   - 全程 cond_resched(), 不占满 CPU; STOP 一个标志就能停。
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/jiffies.h>

#include "comm.h"
#include "memory.h"
#include "ptrscan.h"
#include "bnkrn_diag.h"
#include "sym.h"

#define PTRSCAN_CHUNK (64 * 1024)

extern bool g_bnkrn_unloading;

struct bnkrn_ptrscan
{
	struct work_struct work;
	struct mm_struct *mm;      /* 持有引用, 扫描结束才 put */
	u64 target;
	u64 span;
	u64 range_start;
	u64 range_end;
	u32 flags;
	u32 state;
	u32 max_results;
	u32 count;
	u32 truncated;
	u64 bytes_scanned;
	u64 total_bytes;
	u64 errors;
	int  err;
	bool stop_req;
	bool busy;
	u64 *results;
};

static struct bnkrn_ptrscan g_ps;
static DEFINE_SPINLOCK(g_ps_lock);
static DEFINE_MUTEX(g_ps_mutex);
static bool g_ps_inited;

static void ptrscan_put_mm(struct bnkrn_ptrscan *ps)
{
	if (ps->mm) {
		bnkrn_session_mm_put(ps->mm);
		ps->mm = NULL;
	}
}

static void ptrscan_work_fn(struct work_struct *work)
{
	struct bnkrn_ptrscan *ps = container_of(work, struct bnkrn_ptrscan, work);
	struct bnkrn_vma_info vi;
	char *buf;
	u64 cursor = 0;
	u64 target, limit;
	u32 flags;

	buf = vmalloc(PTRSCAN_CHUNK);
	if (!buf) {
		spin_lock_irq(&g_ps_lock);
		ps->state = BNKRN_PTRSCAN_ERROR;
		ps->err = -ENOMEM;
		spin_unlock_irq(&g_ps_lock);
		ptrscan_put_mm(ps);
		goto done;
	}

	target = ps->target;
	limit = target + ps->span;
	flags = ps->flags;

	/* 先统计总字节数, 给 GET 一个百分比进度 */
	{
		u64 total = 0;

		while (bnkrn_vma_next(ps->mm, &cursor, &vi) == 0) {
			u64 s = vi.start, e = vi.end;

			if (!(flags & BNKRN_PTRSCAN_F_ALL_VMA)) {
				s = max(s, ps->range_start);
				e = min(e, ps->range_end);
			}
			if (e > s)
				total += e - s;
			if (READ_ONCE(g_bnkrn_unloading) || READ_ONCE(ps->stop_req))
				break;
		}
		spin_lock_irq(&g_ps_lock);
		ps->total_bytes = total;
		ps->state = BNKRN_PTRSCAN_RUNNING;
		spin_unlock_irq(&g_ps_lock);
	}

	cursor = 0;
	while (bnkrn_vma_next(ps->mm, &cursor, &vi) == 0) {
		u64 pos, end;

		if (READ_ONCE(g_bnkrn_unloading) || READ_ONCE(ps->stop_req))
			break;
		/* 只扫有实页的用户映射: 设备映射 (VM_IO/VM_PFNMAP) 跳过 */
		if (vi.flags & (VM_IO | VM_PFNMAP))
			continue;
		if (!(vi.flags & VM_READ))
			continue;
		if (!(flags & BNKRN_PTRSCAN_F_RDONLY_OK) && !(vi.flags & VM_WRITE))
			continue;

		pos = vi.start;
		end = vi.end;
		if (!(flags & BNKRN_PTRSCAN_F_ALL_VMA)) {
			pos = max(pos, ps->range_start);
			end = min(end, ps->range_end);
		}
		if (end <= pos)
			continue;

		/* 8 字节对齐: 指针槽一定对齐, 少读一半 */
		pos &= ~7ULL;

		while (pos + 8 <= end) {
			size_t len = (size_t)min_t(u64, PTRSCAN_CHUNK, end - pos);
			size_t off;

			if (READ_ONCE(g_bnkrn_unloading) || READ_ONCE(ps->stop_req))
				break;

			if (!bnkrn_read_process_va(ps->mm, (uintptr_t)pos, buf, len)) {
				spin_lock_irq(&g_ps_lock);
				ps->errors++;
				spin_unlock_irq(&g_ps_lock);
				break;   /* 这个 VMA 剩下的部分读不了, 换下一个 */
			}

			for (off = 0; off + 8 <= len; off += 8) {
				u64 v = *(u64 *)(buf + off);
				bool hit;

				if (flags & BNKRN_PTRSCAN_F_EXACT)
					hit = (v == target);
				else
					hit = (v >= target && v < limit);
				if (!hit)
					continue;

				spin_lock_irq(&g_ps_lock);
				if (ps->count < ps->max_results) {
					ps->results[ps->count++] = pos + off;
					bnkrndiag_cnt(BNKRN_CNT_PTR_HIT, 1);
					hit = true;
				} else {
					ps->truncated = 1;
					hit = false;
				}
				spin_unlock_irq(&g_ps_lock);
				if (!hit)
					break;
			}

			spin_lock_irq(&g_ps_lock);
			ps->bytes_scanned += len;
			spin_unlock_irq(&g_ps_lock);

			if (ps->truncated)
				break;
			pos += len;
			cond_resched();
		}

		if (ps->truncated)
			break;
	}

	vfree(buf);

	spin_lock_irq(&g_ps_lock);
	if (ps->state == BNKRN_PTRSCAN_RUNNING)
		ps->state = ps->stop_req ? BNKRN_PTRSCAN_STOPPED : BNKRN_PTRSCAN_DONE;
	spin_unlock_irq(&g_ps_lock);

	ptrscan_put_mm(ps);

done:
	mutex_lock(&g_ps_mutex);
	ps->busy = false;
	mutex_unlock(&g_ps_mutex);
}

int ptrscan_module_init(void)
{
	memset(&g_ps, 0, sizeof(g_ps));
	spin_lock_init(&g_ps_lock);
	mutex_init(&g_ps_mutex);
	INIT_WORK(&g_ps.work, ptrscan_work_fn);
	g_ps.state = BNKRN_PTRSCAN_IDLE;
	g_ps_inited = true;
	return 0;
}

void ptrscan_module_exit(void)
{
	if (!g_ps_inited)
		return;

	WRITE_ONCE(g_ps.stop_req, true);
	cancel_work_sync(&g_ps.work);

	mutex_lock(&g_ps_mutex);
	ptrscan_put_mm(&g_ps);
	kvfree(g_ps.results);
	g_ps.results = NULL;
	memset(&g_ps, 0, sizeof(g_ps));
	INIT_WORK(&g_ps.work, ptrscan_work_fn);
	g_ps.state = BNKRN_PTRSCAN_IDLE;
	mutex_unlock(&g_ps_mutex);
	g_ps_inited = false;
}

long ptrscan_start(struct mm_struct *mm, unsigned long arg)
{
	PTRSCAN_START_REQUEST req;
	u32 max_results;
	long ret = 0;

	if (!arg || !mm)
		return -EINVAL;
	/* VMA 遍历靠 find_vma: 解析不到就扫不了, 明确报错而不是「扫完 0 结果」 */
	if (!bnkrn_find_vma_ready())
		return -EOPNOTSUPP;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;

	if (!(req.flags & (BNKRN_PTRSCAN_F_EXACT | BNKRN_PTRSCAN_F_RANGE)))
		return -EINVAL;
	if (!req.target)
		return -EINVAL;
	if ((req.flags & BNKRN_PTRSCAN_F_RANGE) && req.span == 0)
		return -EINVAL;
	/* start/end 都没给 = 扫全部 VMA (调用方通常只想指定 target) */
	if (req.start == 0 && req.end == 0)
		req.flags |= BNKRN_PTRSCAN_F_ALL_VMA;
	if (!(req.flags & BNKRN_PTRSCAN_F_ALL_VMA)) {
		if (req.end <= req.start)
			return -EINVAL;
	}

	max_results = req.max_results ? req.max_results : BNKRN_PTRSCAN_MAX_RESULTS;
	if (max_results > BNKRN_PTRSCAN_MAX_RESULTS)
		max_results = BNKRN_PTRSCAN_MAX_RESULTS;

	mutex_lock(&g_ps_mutex);
	if (g_ps.busy) {
		mutex_unlock(&g_ps_mutex);
		return -EBUSY;
	}

	kvfree(g_ps.results);
	g_ps.results = kvcalloc(max_results, sizeof(u64), GFP_KERNEL);
	if (!g_ps.results) {
		mutex_unlock(&g_ps_mutex);
		return -ENOMEM;
	}

	spin_lock_irq(&g_ps_lock);
	g_ps.mm = mm;             /* 引用转交 */
	g_ps.target = req.target;
	g_ps.span = (req.flags & BNKRN_PTRSCAN_F_RANGE) ? req.span : 1;
	g_ps.flags = req.flags;
	g_ps.range_start = req.start;
	g_ps.range_end = req.end;
	g_ps.max_results = max_results;
	g_ps.count = 0;
	g_ps.truncated = 0;
	g_ps.bytes_scanned = 0;
	g_ps.total_bytes = 0;
	g_ps.errors = 0;
	g_ps.err = 0;
	g_ps.stop_req = false;
	g_ps.state = BNKRN_PTRSCAN_RUNNING;
	g_ps.busy = true;
	spin_unlock_irq(&g_ps_lock);

	schedule_work(&g_ps.work);
	mutex_unlock(&g_ps_mutex);
	return ret;
}

long ptrscan_get(unsigned long arg)
{
	PTRSCAN_GET_REQUEST req;
	PTRSCAN_STATUS st;
	u64 *tmp = NULL;
	u32 cap, n = 0;
	long ret = 0;

	if (!arg)
		return -EINVAL;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;
	if (!req.results || req.capacity == 0 || req.start_index > BNKRN_PTRSCAN_MAX_RESULTS)
		return -EINVAL;

	cap = min_t(u32, req.capacity, BNKRN_PTRSCAN_MAX_RESULTS);
	tmp = kvcalloc(cap, sizeof(u64), GFP_KERNEL);
	if (!tmp)
		return -ENOMEM;

	/* GET 与 START 互斥: START 会在持锁期间换掉 results 指针并 kvfree
	 * 旧缓冲, 如果 GET 只拿自旋锁, 就可能读到刚被释放的指针 (UAF)。
	 * 这里拿同一把 mutex, 扫描本身不持锁, 不会被拖慢。 */
	mutex_lock(&g_ps_mutex);
	memset(&st, 0, sizeof(st));
	spin_lock_irq(&g_ps_lock);
	st.state = g_ps.state;
	st.count = g_ps.count;
	st.max_results = g_ps.max_results;
	st.truncated = g_ps.truncated;
	st.target = g_ps.target;
	st.bytes_scanned = g_ps.bytes_scanned;
	st.total_bytes = g_ps.total_bytes;
	st.errors = g_ps.errors;
	st.err = g_ps.err;
	if (req.start_index < g_ps.count && g_ps.results) {
		n = min_t(u32, cap, g_ps.count - req.start_index);
		memcpy(tmp, g_ps.results + req.start_index, (size_t)n * sizeof(u64));
	}
	spin_unlock_irq(&g_ps_lock);
	mutex_unlock(&g_ps_mutex);

	if (n && copy_to_user((void __user *)req.results, tmp,
			      (size_t)n * sizeof(u64))) {
		ret = -EFAULT;
		goto out;
	}
	req.count = n;
	req.status = st;
	if (copy_to_user((void __user *)arg, &req, sizeof(req)))
		ret = -EFAULT;

out:
	kvfree(tmp);
	return ret;
}

long ptrscan_stop(void)
{
	WRITE_ONCE(g_ps.stop_req, true);
	return 0;
}
