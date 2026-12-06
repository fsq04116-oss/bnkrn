#ifndef _PTRSCAN_H_
#define _PTRSCAN_H_

/*
 * ptrscan.h — 指针链反向解析 (DRIVER_PROMPT 8·P2「谁指向地址 A」)
 *
 * 用途: 已经拿到某个结构体地址 (比如血量结构 0x6b9b6c0038), 想知道「谁
 * 持有指向它的指针」, 一路往上追到模块基址 + 固定偏移。传统做法是反复
 * 人工扫内存; 这里一次扫描直接给出所有候选槽地址。
 *
 * 实现要点:
 *   - 走 system_wq 的 work, 不新建 kthread —— 新建线程会在 ps/top 里多出
 *     一行特征名, 与「隐藏自身」的定位冲突。
 *   - 只认 8 字节对齐的字; ARM64 上指针一定 8 字节对齐, 对齐扫描能少读
 *     一半内存, 且不会漏。
 *   - VM_IO / VM_PFNMAP 的 VMA 直接跳过 (设备映射, 读了没意义还容易踩坑)。
 *   - 单实例: 驱动本来就是单会话模型, 同时只允许一个扫描在跑。
 */

#include <linux/types.h>

struct mm_struct;

int  ptrscan_module_init(void);
void ptrscan_module_exit(void);

/* mm 必须是带引用的 (bnkrn_session_mm 拿到的):
 * 成功时引用转交给扫描器, 扫描结束/失败时由扫描器释放。 */
long ptrscan_start(struct mm_struct *mm, unsigned long arg);
long ptrscan_get(unsigned long arg);
long ptrscan_stop(void);

#endif /* _PTRSCAN_H_ */
