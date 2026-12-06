/*
 * mmuwatch.c — VA->PA 缓存失效监视
 *
 * 只做一件事: 发现「正在写的那个 mm 的映射变了」就 bump generation。
 * 判据全部是指针相等比较, 不解引用任何参数 (kprobe 里拿到的是裸寄存器,
 * 万一符号签名和假设不符也不会因为解引用错地址而 panic)。
 *
 * 为什么不用 mmu_notifier:
 *   mmu_notifier_ops 的回调签名在 6.12 -> 6.14 之间改过
 *   (invalidate_range_start 的参数从 range 结构变成了 start/end),
 *   而本模块要同时支持 5.10 / 6.1 / 6.6 / 6.12 / 6.18。kprobe + 指针比较
 *   没有版本耦合, 挂不上就退回 TTL, 最坏是「晚 2 秒发现映射变了」。
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/types.h>
#include <linux/kprobes.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/ptrace.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <asm/ptrace.h>

#include "mmuwatch.h"
#include "memory.h"
#include "bnkrn_diag.h"

/* entry.c 定义 */
extern bool g_bnkrn_unloading;

/* 不看 /proc 的前置: 只比较指针, 不解引用 */
static void *g_watch_mm;
static int  g_hooks;
static bool g_inited;

static int mmu_watch = 1;
module_param(mmu_watch, int, 0644);
MODULE_PARM_DESC(mmu_watch, "1=用 kprobe 监视目标 mm 的 map 变动(默认) 0=只靠 TTL 失效");

/* arg0 是 mm 的符号 */
static struct kprobe kp_munmap = {
	.symbol_name = "do_munmap",
};
static struct kprobe kp_madvise = {
	.symbol_name = "do_madvise",
};

/* mm 取自 current->mm 的符号 (do_mmap 的第一个参数是 struct file *) */
static struct kprobe kp_mmap = {
	.symbol_name = "do_mmap",
};

static inline unsigned long kprobe_arg0_arm64(const struct pt_regs *regs)
{
#if defined(CONFIG_ARM64)
	return regs->regs[0];
#elif defined(CONFIG_X86_64)
	return regs->di;
#else
	return 0;
#endif
}

static inline unsigned long kprobe_arg3_arm64(const struct pt_regs *regs)
{
#if defined(CONFIG_ARM64)
	return regs->regs[3];
#elif defined(CONFIG_X86_64)
	return regs->cx;
#else
	return 0;
#endif
}

static inline void bnkrn_mm_touched(void)
{
	if (READ_ONCE(g_bnkrn_unloading))
		return;
	if (!g_watch_mm)
		return;
	bnkrn_tr_cache_invalidate();
}

/* do_munmap(struct mm_struct *mm, ...) */
static int bnkrn_pre_mm_arg(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long a0 = kprobe_arg0_arm64(regs);

	(void)p;
	if (!g_watch_mm || !a0)
		return 0;
	if ((void *)a0 != READ_ONCE(g_watch_mm))
		return 0;
	bnkrn_mm_touched();
	return 0;
}

/* do_madvise(struct mm_struct *mm, start, len, behavior)
 * 只有真正会丢页的 behavior 才需要让缓存失效; MADV_SEQUENTIAL /
 * MADV_WILLNEED 之类每天调用几十次, 每次都清缓存等于把缓存关了。 */
static int bnkrn_pre_madvise(struct kprobe *p, struct pt_regs *regs)
{
	unsigned long a0 = kprobe_arg0_arm64(regs);
	unsigned long behavior = kprobe_arg3_arm64(regs);

	(void)p;
	if (!g_watch_mm || !a0)
		return 0;
	if ((void *)a0 != READ_ONCE(g_watch_mm))
		return 0;
	if (behavior != MADV_DONTNEED && behavior != MADV_FREE &&
	    behavior != MADV_REMOVE)
		return 0;
	bnkrn_mm_touched();
	return 0;
}

/* do_mmap(...) 操作的一定是 current->mm */
static int bnkrn_pre_current_mm(struct kprobe *p, struct pt_regs *regs)
{
	(void)p;
	(void)regs;
	if (!g_watch_mm)
		return 0;
	if (current->mm != READ_ONCE(g_watch_mm))
		return 0;
	bnkrn_mm_touched();
	return 0;
}

int bnkrn_mmuwatch_init(void)
{
	int ret;

	g_inited = true;
	g_watch_mm = NULL;
	g_hooks = 0;

	if (!mmu_watch) {
		pr_info("[bnkrn-mmu] mmu_watch=0, 只保留 TTL 失效\n");
		return 0;
	}

	kp_munmap.pre_handler = bnkrn_pre_mm_arg;
	kp_madvise.pre_handler = bnkrn_pre_madvise;
	kp_mmap.pre_handler = bnkrn_pre_current_mm;

	ret = register_kprobe(&kp_munmap);
	if (ret == 0) {
		g_hooks++;
	} else {
		/* 失败时把结构清零: unregister_kprobe 只认成功的注册,
		 * 留个脏 addr 会在 rmmod 时去拆一个没装上的探针 */
		memset(&kp_munmap, 0, sizeof(kp_munmap));
		pr_info("[bnkrn-mmu] do_munmap 探针挂不上 ret=%d (降级 TTL)\n", ret);
	}

	ret = register_kprobe(&kp_madvise);
	if (ret == 0) {
		g_hooks++;
	} else {
		memset(&kp_madvise, 0, sizeof(kp_madvise));
		pr_info("[bnkrn-mmu] do_madvise 探针挂不上 ret=%d (降级 TTL)\n", ret);
	}

	ret = register_kprobe(&kp_mmap);
	if (ret == 0) {
		g_hooks++;
	} else {
		memset(&kp_mmap, 0, sizeof(kp_mmap));
		pr_info("[bnkrn-mmu] do_mmap 探针挂不上 ret=%d (降级 TTL)\n", ret);
	}

	pr_info("[bnkrn-mmu] generation 失效监视就绪 hooks=%d\n", g_hooks);
	return 0;
}

void bnkrn_mmuwatch_exit(void)
{
	if (!g_inited)
		return;

	if (kp_mmap.addr)
		unregister_kprobe(&kp_mmap);
	if (kp_madvise.addr)
		unregister_kprobe(&kp_madvise);
	if (kp_munmap.addr)
		unregister_kprobe(&kp_munmap);

	kp_mmap.addr = NULL;
	kp_madvise.addr = NULL;
	kp_munmap.addr = NULL;
	g_watch_mm = NULL;
	g_hooks = 0;
	g_inited = false;
}

void bnkrn_mmuwatch_set_target(struct mm_struct *mm)
{
	void *prev = READ_ONCE(g_watch_mm);

	WRITE_ONCE(g_watch_mm, (void *)mm);
	if (prev != (void *)mm)
		bnkrn_tr_cache_invalidate();
}

void bnkrn_mmuwatch_observe(struct mm_struct *mm)
{
	void *prev;

	if (!mm)
		return;
	prev = READ_ONCE(g_watch_mm);
	if (prev == (void *)mm)
		return;

	/* 目标 exec 换 mm / 换绑进程: 旧缓存全部作废 */
	WRITE_ONCE(g_watch_mm, (void *)mm);
	bnkrn_tr_cache_invalidate();
}

void bnkrn_mmuwatch_bump(void)
{
	bnkrn_tr_cache_invalidate();
}

int bnkrn_mmuwatch_hooks(void)
{
	return g_hooks;
}
