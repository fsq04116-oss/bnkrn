#ifndef _COND_H_
#define _COND_H_

/*
 * cond.h — 断点条件与动作 (DRIVER_PROMPT 八·P2「断点带条件 / 带动作」)
 *
 * 现在 wrpbp / clonebp 都是「命中就改写」。实际使用里这是三个问题:
 *   1) 只想在特定状态改 (下蹲才有意义的后坐力补偿)   -> 条件
 *   2) 命中 1000 次只该改 3 次                      -> hit_mod
 *   3) 只想记录命中现场, 不想改                     -> action = 0
 *
 * 条件求值必须在断点上下文里完成: 不解引用锁、不睡眠。
 *   - X 寄存器 / PC / SP / 命中次数: 直接读 pt_regs
 *   - 内存值: copy_from_user_nofault (断点上下文里唯一安全的读法)
 *
 * 条件不满足只跳过「动作」, 命中记录照写 (记录是只读的, 不影响隐蔽性)。
 * 条件本身存在一张 (target, index) 表里, clonebp / wrpbp 各自 32 个槽。
 */

#include <linux/types.h>
#include "comm.h"

struct pt_regs;

#define BNKRN_COND_POINTS 32

void bnkrn_cond_init(void);
void bnkrn_cond_exit(void);

/* 下发/清除条件。req 是已经 copy_from_user 到内核的副本。 */
int  bnkrn_cond_set(const BNKRN_BP_COND_REQUEST *req);

/* 清掉某个 target 的全部条件 (target <= 1; 0xFF = 全部) */
void bnkrn_cond_clear_target(u32 target);

/* 条件是否允许执行动作: true = 允许 (无条件时恒为 true) */
bool bnkrn_cond_allow(u32 target, u32 index, const struct pt_regs *regs, u64 hits);

/* 动作掩码 (BNKRN_ACT_*): 无条件 / action 为 0 时返回 BNKRN_ACT_ALL */
u32  bnkrn_cond_actions(u32 target, u32 index);

#endif /* _COND_H_ */
