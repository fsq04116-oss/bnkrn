#ifndef _BNKRNDIAG_H_
#define _BNKRNDIAG_H_

/*
 * bnkrn_diag.h — 诊断旁路 (DRIVER_PROMPT 6.2 / 八·P0)
 *
 * 背景: hide_driver=1 把 dmesg 路径也一起藏了, 排错变黑盒。这里把所有
 * 「驱动内部发生了什么」累计到内存计数, 通过 netlink OP_DIAG 回用户态:
 *   - 不写 dmesg / 不建 /proc / /sys 节点 -> 不破坏隐藏
 *   - 每类 op 的成功/失败次数、累计与最大耗时
 *   - 页缓存命中率、VA->PA 缓存失效次数 (generation)
 *   - 告警环 (隐藏超限 / kprobe 注册失败 / 写校验失败 ...)
 *   - trace 环 (最近 512 次 op 的时间/参数/返回码), verbose>=1 记失败,
 *     verbose>=2 记全部
 *
 * 计数全部 atomic64, 读路径不取锁; trace 环一把 spinlock, 只在写环时进。
 * 计数下标直接用 comm.h 里的 BNKRN_CNT_* 宏, 协议与内核侧同一份定义,
 * 不存在「头文件与实现各写一套、序号错位」的可能。
 */

#include <linux/types.h>
#include "comm.h"

void bnkrndiag_init(void);
void bnkrndiag_exit(void);

/* 单调时钟, 单位 ns。不睡眠, 任何上下文可调。 */
u64 bnkrndiag_now(void);

/* 记录一次 op: ret==0 记成功, 否则记失败; ns==0 表示不计耗时。
 * arg 会被原样记进 trace 环, 便于和用户态日志对齐。 */
void bnkrndiag_op(u32 op, long ret, u64 ns, unsigned long arg);

/* 计数 +n / 读计数 */
void bnkrndiag_cnt(u32 c, u64 n);
u64  bnkrndiag_cnt_get(u32 c);

/* 告警: 进环 (最多 32 条), 不写 printk (隐藏前提) */
void bnkrndiag_warn(const char *tag, u32 code, u64 v1);

/* 当前 verbose 等级 (0/1/2) */
int bnkrndiag_verbose(void);
int bnkrndiag_set_verbose(u32 v);

/* 填充 BNKRN_DIAG (调用方自己提供缓冲, 约 12 KiB) */
int bnkrndiag_get(BNKRN_DIAG *out);

/* OP_DIAG / OP_DIAG_TRACE / OP_DIAG_DUMP 的实现入口 (arg 是用户指针) */
long bnkrndiag_ctrl(unsigned long arg);
long bnkrndiag_trace(unsigned long arg);
long bnkrndiag_dump(unsigned long arg);

#endif /* _BNKRNDIAG_H_ */
