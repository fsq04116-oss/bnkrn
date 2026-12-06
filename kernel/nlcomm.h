#ifndef _BNKRN_NLCOMM_H_
#define _BNKRN_NLCOMM_H_

/*
 * nlcomm.h — netlink 私有通道 (无节点, 无 hook)
 *
 * 内核注册一个私有 AF_NETLINK 协议号; 用户态 socket(AF_NETLINK, SOCK_RAW, unit)
 * 发一条 BNKRN_NL_MSG, 内核在同一个发送进程上下文里执行 dispatch, 再回一条
 * 同结构消息填 result。
 *
 * 相比改 /dev/null 的 inode->i_fop:
 *   - 不写任何内核对象 (inode / fops / 页表都不碰)
 *   - /dev 与 /proc 下都没有节点
 *   - 不需要 chrdev_open 语义, 不依赖 devtmpfs
 * 唯一暴露点是 /proc/net/netlink 里多一条 proto 记录 (需 root 才能读)。
 */

#include <linux/types.h>

/* 由 entry.c 提供: 与 ioctl 完全相同的分发入口 */
long bnkrn_dispatch_ioctl(unsigned int cmd, unsigned long arg);

/* 带 portid 的入口: 会话按真实 netlink portid 隔离。
 * 多连接/多进程同时使用时, 各自的 BIND/UNBIND 不会互相踩。 */
long bnkrn_dispatch_port(unsigned int cmd, unsigned long arg, u32 portid);

/* v3 鉴权 (entry.c 实现, nlcomm.c 使用):
 * auth_token=0 时 bnkrn_auth_required() 恒 false, 行为与旧版一致。 */
bool bnkrn_auth_required(void);
bool bnkrn_auth_check(u64 token);

int bnkrn_nl_install(void);
void bnkrn_nl_remove(void);
int bnkrn_nl_unit(void); /* 当前使用的 netlink 协议号, 未装为 -1 */

#endif /* _BNKRN_NLCOMM_H_ */
