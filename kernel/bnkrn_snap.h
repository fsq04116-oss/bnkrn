#ifndef _BNKRNSNAP_H_
#define _BNKRNSNAP_H_

/*
 * bnkrn_snap.h — 内存差异快照 (DRIVER_PROMPT 8.1 / 八·P1)
 *
 * 现状: 定位血量是「扫全内存 -> 128 个候选 -> 人工判断」, 效率极低。
 * 有了快照就变成:
 *
 *     SNAP_CREATE(LIST, 候选地址表)      // 记基线
 *     让角色掉血
 *     SNAP_DIFF(handle)                  // 只有个位数结果
 *
 * 两种模式:
 *   LIST     调用方给地址表, 驱动逐项记值。适合「已经有一批候选, 想确认
 *            哪一个跟着变化」。
 *   PAGEHASH 调用方给一段 VA 区间, 驱动按页算 64 位 hash。适合「完全不知道
 *            在哪, 但知道大概某段堆里」: diff 只回「哪几页变了」, 再在页内
 *            细扫, 搜索空间直接砍两个数量级。
 *
 * 数据全部放 kvzalloc 的内存里, 不落盘、不进 dmesg; 进程退出/模块卸载
 * 时统一释放。
 */

#include <linux/types.h>

struct mm_struct;

int  bnkrnsnap_module_init(void);
void bnkrnsnap_module_exit(void);

/* arg 均为用户态指针, 语义见 comm.h 对应结构 */
long bnkrnsnap_create(struct mm_struct *mm, unsigned long arg);
long bnkrnsnap_take(struct mm_struct *mm, unsigned long arg);
long bnkrnsnap_diff(struct mm_struct *mm, unsigned long arg);
long bnkrnsnap_destroy(unsigned long arg);
long bnkrnsnap_info(unsigned long arg);

#endif /* _BNKRNSNAP_H_ */
