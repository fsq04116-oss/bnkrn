#ifndef _BNKRN_HIDE_H_
#define _BNKRN_HIDE_H_

/*
 * hide.h — 文件/进程隐藏对外接口 (hide.c 原本没有头文件, 靠 extern 接,
 * 这里补上, 避免 -Werror=implicit-function-declaration 在不同内核版本上
 * 表现不一致)
 */

#include <linux/types.h>

int hide_file(const char *path);
int hide_process(pid_t pid);
int unhide_all(void);

/* v3: OP_HIDE_CFG —— 上限读写 + 溢出计数
 *   入参 max_files/max_pids 为 0 表示不改; 出参一律回填当前真实值。
 *   超上限的请求不再静默失败: 计数进 OP_DIAG, 并返回 -ENOSPC。 */
long hide_cfg(unsigned long uarg);

#endif /* _BNKRN_HIDE_H_ */
