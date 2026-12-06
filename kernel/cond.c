/*
 * cond.c — 断点条件/动作表
 *
 * 表结构很小 (2 * 32 * 80 字节 ≈ 5 KiB), 直接静态数组。
 * 写条件: process 上下文, 拿 spinlock 改。
 * 读条件: 断点/异常上下文, 拿 spinlock 拷一份快照出来, 出锁后再求值
 *        (SRC_MEM 的 nofault 读虽然不睡, 但也别在 irq-off 里做大拷贝)。
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/ptrace.h>
#include <linux/sched.h>
#include <asm/ptrace.h>

#include "comm.h"
#include "cond.h"
#include "sym.h"
#include "bnkrn_diag.h"

struct bnkrn_cond_entry
{
	bool valid;
	BNKRN_BP_COND_REQUEST c;
};

static struct bnkrn_cond_entry g_cond[2][BNKRN_COND_POINTS];
static DEFINE_SPINLOCK(g_cond_lock);
static bool g_cond_inited;

void bnkrn_cond_init(void)
{
	memset(g_cond, 0, sizeof(g_cond));
	spin_lock_init(&g_cond_lock);
	g_cond_inited = true;
}

void bnkrn_cond_exit(void)
{
	memset(g_cond, 0, sizeof(g_cond));
}

static bool cond_target_ok(u32 target)
{
	return target <= BNKRN_COND_TARGET_CLONEBP;
}

int bnkrn_cond_set(const BNKRN_BP_COND_REQUEST *req)
{
	unsigned long flags;
	u32 idx = 0;
	bool all;

	if (!req || !cond_target_ok(req->target))
		return -EINVAL;
	if (req->src > BNKRN_COND_SRC_MEM || req->op > BNKRN_COND_OP_RANGE)
		return -EINVAL;

	all = (req->point_index == 0xFFFFFFFFu);
	if (!all && req->point_index >= BNKRN_COND_POINTS)
		return -EINVAL;

	spin_lock_irqsave(&g_cond_lock, flags);
	if (!req->enable) {
		if (all) {
			memset(g_cond[req->target], 0,
			       sizeof(g_cond[req->target]));
		} else {
			memset(&g_cond[req->target][req->point_index], 0,
			       sizeof(g_cond[0][0]));
		}
		spin_unlock_irqrestore(&g_cond_lock, flags);
		return 0;
	}

	/* action == 0 归一成 ALL: 调用方传 0 的意思就是「都做」 */
	do {
		struct bnkrn_cond_entry *e;

		idx = all ? idx : req->point_index;
		e = &g_cond[req->target][idx];
		memset(e, 0, sizeof(*e));
		e->c = *req;
		e->c.action = req->action ? req->action : BNKRN_ACT_ALL;
		e->c.point_index = idx;
		e->valid = true;
		idx++;
		if (!all)
			break;
	} while (idx < BNKRN_COND_POINTS);

	spin_unlock_irqrestore(&g_cond_lock, flags);
	return 0;
}

void bnkrn_cond_clear_target(u32 target)
{
	unsigned long flags;

	if (target == 0xFF) {
		memset(g_cond, 0, sizeof(g_cond));
		return;
	}
	if (!cond_target_ok(target))
		return;
	spin_lock_irqsave(&g_cond_lock, flags);
	memset(g_cond[target], 0, sizeof(g_cond[target]));
	spin_unlock_irqrestore(&g_cond_lock, flags);
}

/* ---- 求值 ---- */

static bool cond_load(const struct pt_regs *regs,
		      const BNKRN_BP_COND_REQUEST *c, u64 hits, u64 *out)
{
	u64 v = 0;

	switch (c->src) {
	case BNKRN_COND_SRC_REG:
#if defined(CONFIG_ARM64)
		if (!regs || c->reg > 30)
			return false;
		v = (u64)regs->regs[c->reg];
#else
		/* x86_64 上条件寄存器通道不开放 (pt_regs 字段名不同, 且这边
		 * 主要跑 arm64), 明确返回「取不到」而不是瞎读。 */
		return false;
#endif
		break;
	case BNKRN_COND_SRC_PC:
		if (!regs)
			return false;
		v = (u64)instruction_pointer((struct pt_regs *)regs);
		break;
	case BNKRN_COND_SRC_SP:
		if (!regs)
			return false;
#if defined(CONFIG_ARM64)
		v = (u64)regs->sp;
#else
		return false;
#endif
		break;
	case BNKRN_COND_SRC_HITS:
		v = hits;
		break;
	case BNKRN_COND_SRC_MEM:
		if (bnkrn_copy_from_user_nofault(&v, (const void __user *)c->addr,
						sizeof(v)))
			return false;
		break;
	default:
		return false;
	}

	*out = v;
	return true;
}

static bool cond_eval_once(const BNKRN_BP_COND_REQUEST *c,
			   const struct pt_regs *regs, u64 hits)
{
	u64 v = 0;

	if (!cond_load(regs, c, hits, &v))
		return false;

	switch (c->op) {
	case BNKRN_COND_OP_EQ:    return v == c->val;
	case BNKRN_COND_OP_NE:    return v != c->val;
	case BNKRN_COND_OP_LT:    return v < c->val;
	case BNKRN_COND_OP_GT:    return v > c->val;
	case BNKRN_COND_OP_LE:    return v <= c->val;
	case BNKRN_COND_OP_GE:    return v >= c->val;
	case BNKRN_COND_OP_MASK:  return (v & c->mask) == (c->val & c->mask);
	case BNKRN_COND_OP_RANGE: return v >= c->val && v <= c->val2;
	default:                 return false;
	}
}

/* 取一份快照, 出锁再求值 */
static bool cond_snapshot(u32 target, u32 index, BNKRN_BP_COND_REQUEST *out)
{
	unsigned long flags;
	bool valid;

	if (!cond_target_ok(target) || index >= BNKRN_COND_POINTS)
		return false;

	spin_lock_irqsave(&g_cond_lock, flags);
	valid = g_cond[target][index].valid;
	if (valid)
		*out = g_cond[target][index].c;
	spin_unlock_irqrestore(&g_cond_lock, flags);
	return valid;
}

bool bnkrn_cond_allow(u32 target, u32 index, const struct pt_regs *regs, u64 hits)
{
	BNKRN_BP_COND_REQUEST c;
	bool ok;

	if (!cond_snapshot(target, index, &c))
		return true;   /* 没设条件: 行为与旧版完全一致 */

	if (c.hit_mod > 1 && (hits % c.hit_mod) != 0) {
		bnkrndiag_cnt(BNKRN_CNT_BP_SKIP, 1);
		return false;
	}

	ok = cond_eval_once(&c, regs, hits);
	if (ok)
		bnkrndiag_cnt(BNKRN_CNT_BP_ACT, 1);
	else
		bnkrndiag_cnt(BNKRN_CNT_BP_SKIP, 1);
	return ok;
}

u32 bnkrn_cond_actions(u32 target, u32 index)
{
	BNKRN_BP_COND_REQUEST c;

	if (!cond_snapshot(target, index, &c))
		return BNKRN_ACT_ALL;
	return c.action;
}
