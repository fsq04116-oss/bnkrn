/*
 * bnkrn_snap.c — 内存差异快照
 *
 * 内存账 (上限值, 用户自己控):
 *   LIST     1 Mi 项 -> addr 8MiB + base 8MiB + valid 1MiB
 *   PAGEHASH 256 Ki 页 (1 GiB 区间) -> base 2MiB + valid 256KiB
 * 全部 kvzalloc: 大块走 vmalloc, 小块走 kmalloc, 不占内核栈、不要求连续。
 *
 * 并发: 一把 mutex 护住所有槽位 + 扫描过程。读内存本身会 sleep (vmap),
 * 所以不能在自旋锁里做; 长扫描期间别的快照 op 会排队, 这是有意的 ——
 * 快照是「定位工具」, 不是每帧都调的热路径。
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/jiffies.h>
#include <linux/sched/mm.h>

#include "comm.h"
#include "memory.h"
#include "bnkrn_snap.h"
#include "bnkrn_diag.h"

struct bnkrn_snap_slot
{
	bool used;
	u32 pid;
	u32 mode;
	u32 value_size;
	u32 pad;
	u64 start;          /* PAGEHASH: 区间起点 (页对齐) */
	u64 end;            /* PAGEHASH: 区间终点 (页对齐) */
	u32 count;          /* 条目数 */
	u32 cap;
	u64 *addr;          /* LIST: 地址表; PAGEHASH: NULL */
	u64 *base;          /* 基线值 / hash */
	u8  *valid;         /* 0 = 建基线时读失败, diff 时跳过 */
	u32 last_changed;
	u32 last_truncated;
	u64 errors;
	u64 created_ms;
};

static struct bnkrn_snap_slot g_snaps[BNKRN_SNAP_MAX];
static DEFINE_MUTEX(g_snap_lock);
static bool g_snap_inited;

static u64 snap_now_ms(void)
{
	return (u64)jiffies_to_msecs(jiffies);
}

static bool snap_read_value(struct mm_struct *mm, u64 addr, u32 vsize, u64 *out)
{
	if (vsize == BNKRN_SNAP_VALUE_4) {
		u32 v = 0;

		if (!bnkrn_read_process_va(mm, (uintptr_t)addr, &v, sizeof(v)))
			return false;
		*out = v;
		return true;
	}
	{
		u64 v = 0;

		if (!bnkrn_read_process_va(mm, (uintptr_t)addr, &v, sizeof(v)))
			return false;
		*out = v;
		return true;
	}
}

/* FNV-1a 64: 够快, 够散, 不需要额外表 */
static u64 snap_hash(const u8 *p, size_t n)
{
	u64 h = 0xcbf29ce484222325ULL;
	size_t i;

	for (i = 0; i < n; i++) {
		h ^= (u64)p[i];
		h *= 0x100000001b3ULL;
	}
	return h;
}

static void snap_free_slot(struct bnkrn_snap_slot *s)
{
	kvfree(s->addr);
	kvfree(s->base);
	kvfree(s->valid);
	memset(s, 0, sizeof(*s));
}

static struct bnkrn_snap_slot *snap_get(int32_t handle)
{
	if (handle < 0 || handle >= BNKRN_SNAP_MAX)
		return NULL;
	if (!g_snaps[handle].used)
		return NULL;
	return &g_snaps[handle];
}

int bnkrnsnap_module_init(void)
{
	memset(g_snaps, 0, sizeof(g_snaps));
	mutex_init(&g_snap_lock);
	g_snap_inited = true;
	return 0;
}

void bnkrnsnap_module_exit(void)
{
	int i;

	if (!g_snap_inited)
		return;
	mutex_lock(&g_snap_lock);
	for (i = 0; i < BNKRN_SNAP_MAX; i++) {
		if (g_snaps[i].used)
			snap_free_slot(&g_snaps[i]);
	}
	memset(g_snaps, 0, sizeof(g_snaps));
	mutex_unlock(&g_snap_lock);
	g_snap_inited = false;
}

/* ---- PAGEHASH: 建/刷新基线 ---- */
static long snap_hash_fill(struct mm_struct *mm, struct bnkrn_snap_slot *s)
{
	u8 *page;
	u32 i;
	long ret = 0;

	page = kmalloc(PAGE_SIZE, GFP_KERNEL);
	if (!page)
		return -ENOMEM;

	for (i = 0; i < s->count; i++) {
		u64 va = s->start + (u64)i * PAGE_SIZE;

		if (bnkrn_read_process_va(mm, (uintptr_t)va, page, PAGE_SIZE)) {
			s->base[i] = snap_hash(page, PAGE_SIZE);
			s->valid[i] = 1;
		} else {
			s->base[i] = 0;
			s->valid[i] = 0;
			s->errors++;
		}
		if ((i & 0x3FF) == 0x3FF)
			cond_resched();
	}
	kfree(page);
	return ret;
}

long bnkrnsnap_create(struct mm_struct *mm, unsigned long arg)
{
	SNAP_CREATE_REQUEST req;
	struct bnkrn_snap_slot *s = NULL;
	int i, slot = -1;
	long ret = 0;

	if (!arg || !mm)
		return -EINVAL;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;

	if (req.mode != BNKRN_SNAP_MODE_LIST && req.mode != BNKRN_SNAP_MODE_PAGEHASH)
		return -EINVAL;

	if (req.mode == BNKRN_SNAP_MODE_LIST) {
		if (req.addr_count == 0 || req.addr_count > BNKRN_SNAP_LIST_MAX)
			return -EINVAL;
		if (req.value_size != 0 && req.value_size != BNKRN_SNAP_VALUE_4 &&
		    req.value_size != BNKRN_SNAP_VALUE_8)
			return -EINVAL;
		if (!req.addrs)
			return -EINVAL;
	} else {
		u64 start = PAGE_ALIGN(req.start);
		u64 end = PAGE_ALIGN(req.end);
		u64 pages;

		if (!start || end <= start)
			return -EINVAL;
		pages = (end - start) >> PAGE_SHIFT;
		if (pages == 0 || pages > BNKRN_SNAP_PAGE_MAX)
			return -EINVAL;
	}

	mutex_lock(&g_snap_lock);

	for (i = 0; i < BNKRN_SNAP_MAX; i++) {
		if (!g_snaps[i].used) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		ret = -ENOSPC;
		goto out;
	}
	s = &g_snaps[slot];

	memset(s, 0, sizeof(*s));
	s->pid = req.pid;
	s->mode = req.mode;
	s->value_size = req.value_size ? req.value_size : BNKRN_SNAP_VALUE_8;
	s->created_ms = snap_now_ms();

	if (req.mode == BNKRN_SNAP_MODE_LIST) {
		s->count = req.addr_count;
		s->cap = req.addr_count;
		s->addr = kvcalloc(s->count, sizeof(u64), GFP_KERNEL);
		s->base = kvcalloc(s->count, sizeof(u64), GFP_KERNEL);
		s->valid = kvcalloc(s->count, sizeof(u8), GFP_KERNEL);
		if (!s->addr || !s->base || !s->valid) {
			ret = -ENOMEM;
			goto fail;
		}
		if (copy_from_user(s->addr, (void __user *)req.addrs,
				   (size_t)s->count * sizeof(u64))) {
			ret = -EFAULT;
			goto fail;
		}
		for (i = 0; i < (int)s->count; i++) {
			if (snap_read_value(mm, s->addr[i], s->value_size,
					    &s->base[i])) {
				s->valid[i] = 1;
			} else {
				s->valid[i] = 0;
				s->errors++;
			}
		}
	} else {
		s->start = PAGE_ALIGN(req.start);
		s->end = PAGE_ALIGN(req.end);
		s->count = (u32)((s->end - s->start) >> PAGE_SHIFT);
		s->cap = s->count;
		s->base = kvcalloc(s->count, sizeof(u64), GFP_KERNEL);
		s->valid = kvcalloc(s->count, sizeof(u8), GFP_KERNEL);
		if (!s->base || !s->valid) {
			ret = -ENOMEM;
			goto fail;
		}
		ret = snap_hash_fill(mm, s);
		if (ret)
			goto fail;
	}

	s->used = true;
	req.handle = slot;
	req.entry_count = s->count;
	req.errors = (u32)s->errors;
	mutex_unlock(&g_snap_lock);

	if (copy_to_user((void __user *)arg, &req, sizeof(req))) {
		/* 出参没写回去: 调用方拿不到句柄, 这个快照就没人能销毁,
		 * 这里直接回收, 不留孤儿 */
		mutex_lock(&g_snap_lock);
		s = snap_get(slot);
		if (s)
			snap_free_slot(s);
		mutex_unlock(&g_snap_lock);
		return -EFAULT;
	}
	return 0;

fail:
	snap_free_slot(s);
out:
	mutex_unlock(&g_snap_lock);
	return ret;
}

long bnkrnsnap_take(struct mm_struct *mm, unsigned long arg)
{
	int32_t handle = -1;
	struct bnkrn_snap_slot *s;
	long ret = 0;
	u32 i;

	if (!arg || !mm)
		return -EINVAL;
	if (copy_from_user(&handle, (void __user *)arg, sizeof(handle)))
		return -EFAULT;

	mutex_lock(&g_snap_lock);
	s = snap_get(handle);
	if (!s) {
		mutex_unlock(&g_snap_lock);
		return -EINVAL;
	}

	s->errors = 0;
	if (s->mode == BNKRN_SNAP_MODE_LIST) {
		for (i = 0; i < s->count; i++) {
			u64 v = 0;

			if (snap_read_value(mm, s->addr[i], s->value_size, &v)) {
				s->base[i] = v;
				s->valid[i] = 1;
			} else {
				s->valid[i] = 0;
				s->errors++;
			}
		}
	} else {
		ret = snap_hash_fill(mm, s);
	}
	s->created_ms = snap_now_ms();
	mutex_unlock(&g_snap_lock);
	return ret;
}

long bnkrnsnap_diff(struct mm_struct *mm, unsigned long arg)
{
	SNAP_DIFF_REQUEST req;
	SNAP_DIFF_RECORD *recs = NULL;
	struct bnkrn_snap_slot *s;
	u32 cap, i, changed = 0, filled = 0;
	long ret = 0;

	if (!arg || !mm)
		return -EINVAL;
	if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
		return -EFAULT;
	if (!req.records)
		return -EINVAL;

	cap = req.capacity;
	if (cap == 0 || cap > BNKRN_SNAP_DIFF_MAX)
		return -EINVAL;

	recs = kvcalloc(cap, sizeof(*recs), GFP_KERNEL);
	if (!recs)
		return -ENOMEM;

	mutex_lock(&g_snap_lock);
	s = snap_get(req.handle);
	if (!s) {
		ret = -EINVAL;
		goto out;
	}

	if (s->mode == BNKRN_SNAP_MODE_LIST) {
		for (i = 0; i < s->count; i++) {
			u64 v = 0;

			if (!s->valid[i])
				continue;
			if (!snap_read_value(mm, s->addr[i], s->value_size, &v))
				continue;
			if (v == s->base[i])
				continue;
			changed++;
			if (filled < cap) {
				recs[filled].addr = s->addr[i];
				recs[filled].old = s->base[i];
				recs[filled].new = v;
				filled++;
			}
		}
	} else {
		u8 *page = kmalloc(PAGE_SIZE, GFP_KERNEL);

		if (!page) {
			ret = -ENOMEM;
			goto out;
		}
		for (i = 0; i < s->count; i++) {
			u64 va = s->start + (u64)i * PAGE_SIZE;
			u64 h;

			if (!s->valid[i])
				continue;
			if (!bnkrn_read_process_va(mm, (uintptr_t)va, page, PAGE_SIZE))
				continue;
			h = snap_hash(page, PAGE_SIZE);
			if (h == s->base[i])
				continue;
			changed++;
			if (filled < cap) {
				recs[filled].addr = va;
				recs[filled].old = s->base[i];
				recs[filled].new = h;
				filled++;
			}
			if ((i & 0x3FF) == 0x3FF)
				cond_resched();
		}
		kfree(page);
	}

	s->last_changed = changed;
	s->last_truncated = (changed > filled) ? 1 : 0;
	bnkrndiag_cnt(BNKRN_CNT_SNAP_CHANGED, changed);

	req.changed = changed;
	req.count = filled;
	req.truncated = s->last_truncated;

	if (filled && copy_to_user((void __user *)req.records, recs,
				   (size_t)filled * sizeof(*recs))) {
		ret = -EFAULT;
		goto out;
	}
	mutex_unlock(&g_snap_lock);

	if (copy_to_user((void __user *)arg, &req, sizeof(req)))
		ret = -EFAULT;
	kvfree(recs);
	return ret;

out:
	mutex_unlock(&g_snap_lock);
	kvfree(recs);
	return ret;
}

long bnkrnsnap_destroy(unsigned long arg)
{
	int32_t handle = -1;
	struct bnkrn_snap_slot *s;
	long ret = 0;

	if (!arg)
		return -EINVAL;
	if (copy_from_user(&handle, (void __user *)arg, sizeof(handle)))
		return -EFAULT;

	mutex_lock(&g_snap_lock);
	s = snap_get(handle);
	if (!s) {
		ret = -EINVAL;
	} else {
		snap_free_slot(s);
	}
	mutex_unlock(&g_snap_lock);
	return ret;
}

long bnkrnsnap_info(unsigned long arg)
{
	SNAP_INFO info;
	struct bnkrn_snap_slot *s;
	long ret = 0;

	if (!arg)
		return -EINVAL;
	if (copy_from_user(&info, (void __user *)arg, sizeof(info)))
		return -EFAULT;

	mutex_lock(&g_snap_lock);
	s = snap_get(info.handle);
	if (!s) {
		ret = -EINVAL;
		goto out;
	}
	info.mode = s->mode;
	info.pid = s->pid;
	info.value_size = s->value_size;
	info.start = s->start;
	info.end = s->end;
	info.entries = s->count;
	info.capacity = s->cap;
	info.changed = s->last_changed;
	info.truncated = s->last_truncated;
	info.errors = (u32)s->errors;
	info.created_ms = s->created_ms;
	mutex_unlock(&g_snap_lock);

	if (copy_to_user((void __user *)arg, &info, sizeof(info)))
		return -EFAULT;
	return 0;

out:
	mutex_unlock(&g_snap_lock);
	return ret;
}
