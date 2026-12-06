#ifndef _MMUWATCH_H_
#define _MMUWATCH_H_

/*
 * mmuwatch.h — VA->PA 缓存失效监视 (DRIVER_PROMPT 6.3 / 八·P1)
 *
 * 问题: 页映射缓存按 VA 缓存 PA。目标进程 munmap + mmap 同一 VA 区间后,
 *       缓存里的 PA 指向已释放的物理页 —— 读出来是垃圾数据, 但驱动返回
 *       成功。静默读错的危害大于报错。
 *
 * 方案 (比 mmu_notifier 轻, 不依赖版本相关的 mmu_notifier_ops 布局):
 *   在 do_mmap / do_munmap / do_madvise / do_mremap 上挂 kprobe, 只比较
 *   第一个参数 (或 current->mm) 是不是我们正在写的那个 mm; 是就
 *   generation + 1, 翻译缓存整表惰性失效 (槽位自带 gen 快照, 不用遍历清表)。
 *
 * 代价: 这四个函数是进程级 mmap/munmap 的必经点, 每次多两次指针比较。
 *       挂不上 (符号被裁/改签名) 时自动降级为只靠 TTL, 不影响功能。
 * 开关: 模块参数 mmu_watch=0 关掉。
 */

#include <linux/types.h>

struct mm_struct;

int  bnkrn_mmuwatch_init(void);
void bnkrn_mmuwatch_exit(void);

/* 切换被监视的 mm (bind/destroy 时调用, NULL = 停止监视) */
void bnkrn_mmuwatch_set_target(struct mm_struct *mm);

/* 每次取 mm 时调用: mm 变了 (exec / 换进程) 就自动重挂 + 缓存失效 */
void bnkrn_mmuwatch_observe(struct mm_struct *mm);

/* 手动失效一次 (OP_CACHE_FLUSH) */
void bnkrn_mmuwatch_bump(void);

/* 已成功挂上的探针数 (OP_DIAG 里能看到; 0 = 全部降级为 TTL 失效) */
int bnkrn_mmuwatch_hooks(void);

#endif /* _MMUWATCH_H_ */
