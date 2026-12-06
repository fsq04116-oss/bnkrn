/*
 * nlcomm.c — netlink 私有通道
 *
 * 无设备节点, 无 inode/fops 改写, 无 kprobe hook。内核侧只做三件事:
 *   netlink_kernel_create   注册私有协议号
 *   input 回调              在发送进程上下文里执行 bnkrn_dispatch_port(portid)
 *   netlink_unicast         把 result 回给发送方
 *
 * 因为内核 socket 的 input 回调是在用户 sendmsg 的 syscall 上下文里同步调用的,
 * current 就是调用者, 所以 arg 里的用户指针可以直接 copy_from_user,
 * 语义与 ioctl 第三参数完全一致, 上层 dispatch 一行都不用改。
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <generated/uapi/linux/version.h>
#include <linux/netlink.h>
#include <net/netlink.h>
#include <linux/skbuff.h>
#include <linux/mutex.h>
#include <linux/string.h>
#include <net/sock.h>
#include <net/net_namespace.h>

#include "comm.h"
#include "sym.h"
#include "nlcomm.h"
#include "modhide.h"
#include "bnkrn_diag.h"
#include <linux/spinlock.h>

/* 已通过 OP_AUTH 的发送方 portid。netlink 的 portid 是每次 bind 时内核
 * 分配的, 进程重启就变, 所以这里不担心泄漏 —— 进程死了条目也就没人用了。
 * 8 条足够: 正常只有一个 daemon 在用。
 */
#define BNKRN_AUTH_PORTS 8
static u32 g_auth_ports[BNKRN_AUTH_PORTS];
static DEFINE_SPINLOCK(g_auth_lock);

static bool nl_port_allowed(u32 portid)
{
	unsigned long flags;
	bool ok = false;
	int i;

	spin_lock_irqsave(&g_auth_lock, flags);
	for (i = 0; i < BNKRN_AUTH_PORTS; i++) {
		if (g_auth_ports[i] == portid && portid) {
			ok = true;
			break;
		}
	}
	spin_unlock_irqrestore(&g_auth_lock, flags);
	return ok;
}

static void nl_port_allow(u32 portid)
{
	unsigned long flags;
	int i, slot = -1;

	if (!portid)
		return;
	spin_lock_irqsave(&g_auth_lock, flags);
	for (i = 0; i < BNKRN_AUTH_PORTS; i++) {
		if (g_auth_ports[i] == portid) {
			slot = i;
			break;
		}
		if (slot < 0 && !g_auth_ports[i])
			slot = i;
	}
	if (slot < 0)
		slot = 0;   /* 满了就顶掉第一条 */
	g_auth_ports[slot] = portid;
	spin_unlock_irqrestore(&g_auth_lock, flags);
}

/* 老内核头里可能没有这两个位(3.9 起才有), 自己兜底 */
#ifndef NL_CFG_F_NONROOT_RECV
#define NL_CFG_F_NONROOT_RECV (1 << 0)
#endif
#ifndef NL_CFG_F_NONROOT_SEND
#define NL_CFG_F_NONROOT_SEND (1 << 1)
#endif

/* 候选协议号: 从高往低试, 23..31 在内核里没有固定用途。
 * NETLINK_GENERIC(16)/KOBJECT_UEVENT(15)/SELINUX(7) 等全部避开。 */
#define BNKRN_NL_UNIT_MIN 23
#define BNKRN_NL_UNIT_MAX 31

/* netlink_kernel_cfg.cb_mutex 在 6.12 被上游删除 (锁改成内核内部持有)。
 * 6.1 / 6.6 仍需要显式给一个, 否则 unicast 里出现空锁。 */
#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 12, 0)
#define BNKRN_NL_NEEDS_CB_MUTEX 1
#else
#define BNKRN_NL_NEEDS_CB_MUTEX 0
#endif

static struct sock *g_nl_sk;
static int g_nl_unit = -1;

/* 私有无设备节点通道的协议号。默认固定一个号，用户态只握这一个号。
 * 传 -1 才回到 31..23 全扫：全扫会给我们不认识的协议号发 nlmsg，
 * 某些厂商模块的 input 回调不做长度校验，会直接内核 panic。
 * 用法: insmod bnkrn.ko nl_unit=29  或  insmod bnkrn.ko nl_unit=-1 */
static int nl_unit = 29;
module_param(nl_unit, int, 0644);
MODULE_PARM_DESC(nl_unit, "netlink 协议号 23..31 固定单号; -1 = 31..23 全扫(不推荐)");

#if BNKRN_NL_NEEDS_CB_MUTEX
static DEFINE_MUTEX(g_nl_cb_mutex);
#endif

/* 6.6 起 netlink_kernel_cfg.input 返回 void */
static void bnkrn_nl_input(struct sk_buff *skb)
{
	const struct nlmsghdr *nlh;
	const BNKRN_NL_MSG *req;
	BNKRN_NL_MSG *reply_msg;
	bool v4;
	u32 req_op = 0, req_seq = 0;
	u64 req_arg = 0;
	struct nlmsghdr *rnlh;
	struct sk_buff *rskb;
	u32 portid;
	long ret;

	if (unlikely(!skb || skb->len < NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)))
		return;

	nlh = nlmsg_hdr(skb);
	/* 三重长度校验: skb 长度 / nlmsg_len / 载荷是否装得下整条消息。
	 * 少一条就可能被长度造假的包打下内核。 */
	if (nlh->nlmsg_len < NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG) ||
	    (size_t)nlh->nlmsg_len > skb->len)
		return;

	req = (const BNKRN_NL_MSG *)NLMSG_DATA(nlh);
	if (req->magic != BNKRN_NL_MAGIC && req->magic != BNKRN_NL_MAGIC_V4)
		return;

	/* v4: 24 字节消息, 带 seq。用 magic 区分, 老客户端无需改动。 */
	v4 = (req->magic == BNKRN_NL_MAGIC_V4);
	if (v4) {
		const BNKRN_NL_MSG_V4 *q4 = (const BNKRN_NL_MSG_V4 *)req;

		if (unlikely(nlh->nlmsg_len < NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG_V4)))
			return;
		req_op = q4->op;
		req_arg = q4->arg;
		req_seq = q4->seq;
	} else {
		req_op = req->op;
		req_arg = req->arg;
		req_seq = 0;
	}

	portid = NETLINK_CB(skb).portid;
	/* portid==0 是内核自己; 回包会打到内核 socket 上 */
	if (unlikely(portid == 0))
		return;

	/* op 白名单: 只接受本驱动定义的操作码区间, 其它一律丢弃不回包,
	 * 避免任何意外输入被 dispatch 当成合法 cmd 深解引用。 */
	/* 上界原来是 0x3F, 但 OP_WRPBP_SET_FREGS 是 0x56 —— 落在区间外,
	 * 请求被静默丢掉, 用户态只能等到 recv 超时, 看起来像 err=-1。
	 * 按 comm.h 实际用到的最大 opcode 放宽。 */
	if (req_op <= BNKRN_OP_BASE || req_op > BNKRN_OP_BASE + 0xFF)
		return;

	/* 在发送进程上下文里跑, arg 是用户指针, dispatch 里自己 copy_from/to_user */
	/* v3 鉴权: auth_token 非 0 时, 没握过手连接过来的 op 一律 -EACCES。
	 * OP_AUTH 本身放行, 否则永远没法握手。 */
	if (bnkrn_auth_required() && req_op != OP_AUTH &&
	    !nl_port_allowed(portid)) {
		bnkrndiag_cnt(BNKRN_CNT_AUTH_FAIL, 1);
		ret = -EACCES;
	} else {
		ret = bnkrn_dispatch_port(req_op, (unsigned long)req_arg, portid);
		if (req_op == OP_AUTH && ret == 0)
			nl_port_allow(portid);
	}

	if (v4) {
		BNKRN_NL_MSG_V4 *r4;

		rskb = bnkrn_alloc_skb(NLMSG_SPACE(sizeof(BNKRN_NL_MSG_V4)),
				       GFP_ATOMIC);
		if (!rskb)
			return;
		rnlh = nlmsg_put(rskb, 0, 0, 0, sizeof(BNKRN_NL_MSG_V4), 0);
		if (!rnlh)
			return;
		r4 = (BNKRN_NL_MSG_V4 *)NLMSG_DATA(rnlh);
		r4->magic = BNKRN_NL_MAGIC_V4;
		r4->op = req_op;
		r4->arg = req_arg;
		r4->result = ret;
		r4->seq = req_seq;   /* 原样回填: 客户端据此丢弃过期回复 */
		r4->flags = bnkrn_modhide_state() ? BNKRN_NL_FLAG_HIDDEN : 0;
	} else {
		rskb = bnkrn_alloc_skb(NLMSG_SPACE(sizeof(BNKRN_NL_MSG)), GFP_ATOMIC);
		if (!rskb)
			return;
		rnlh = nlmsg_put(rskb, 0, 0, 0, sizeof(BNKRN_NL_MSG), 0);
		if (!rnlh)
			return;
		reply_msg = (BNKRN_NL_MSG *)NLMSG_DATA(rnlh);
		reply_msg->magic = BNKRN_NL_MAGIC;
		reply_msg->op = req_op;
		reply_msg->arg = req_arg;
		reply_msg->result = ret;
	}

	/* 发送方已退出时这里返回 -ECONNREFUSED, 忽略即可 */
	(void)bnkrn_netlink_unicast(g_nl_sk, rskb, portid, MSG_DONTWAIT);
}

int bnkrn_nl_install(void)
{
	struct netlink_kernel_cfg cfg;
	int unit, ret = -EOPNOTSUPP;
	int BNKRN_NL_UNIT_LO = BNKRN_NL_UNIT_MIN, BNKRN_NL_UNIT_HI = BNKRN_NL_UNIT_MAX;

	if (g_nl_sk)
		return 0;

	if (!bnkrn_netlink_available()) {
		pr_err("bnkrn: netlink 符号未解析到, 无法建立通道\n");
		return -EOPNOTSUPP;
	}

	memset(&cfg, 0, sizeof(cfg));
	cfg.input = bnkrn_nl_input;
	/* 允许非 root 进程 bind 非零 portid(收) 与 send(发)。
	 * 不开这两个 flag, 普通 app 一 bind 就是 -EPERM, 用户态表现为 err=-1。 */
	cfg.flags = NL_CFG_F_NONROOT_RECV | NL_CFG_F_NONROOT_SEND;
#if BNKRN_NL_NEEDS_CB_MUTEX
	cfg.cb_mutex = &g_nl_cb_mutex;
#endif

	{
		int lo = BNKRN_NL_UNIT_MIN, hi = BNKRN_NL_UNIT_MAX;
		if (nl_unit >= BNKRN_NL_UNIT_MIN && nl_unit <= BNKRN_NL_UNIT_MAX) {
			lo = hi = nl_unit;   /* 默认: 只注册这一个号 */
		} else if (nl_unit != -1) {
			pr_warn("bnkrn: nl_unit=%d 非法, 用默认 29\n", nl_unit);
			lo = hi = 29;
		}
		BNKRN_NL_UNIT_LO = lo;
		BNKRN_NL_UNIT_HI = hi;
	}
	for (unit = BNKRN_NL_UNIT_HI; unit >= BNKRN_NL_UNIT_LO; unit--) {
		g_nl_sk = bnkrn_netlink_kernel_create(&init_net, unit, &cfg);
		if (IS_ERR(g_nl_sk)) {
			ret = (int)PTR_ERR(g_nl_sk);
			g_nl_sk = NULL;
			continue;
		}
		if (g_nl_sk) {
			g_nl_unit = unit;
			pr_info("bnkrn: netlink 通道就绪 unit=%d (无设备节点) by白柠\n", unit);
			return 0;
		}
		ret = -EBUSY;
	}

	pr_err("bnkrn: netlink 协议号 %d..%d 全被占用 (可用 insmod bnkrn.ko nl_unit=N 换号)\n",
	       BNKRN_NL_UNIT_LO, BNKRN_NL_UNIT_HI);
	g_nl_sk = NULL;
	return ret;
}

void bnkrn_nl_remove(void)
{
	if (!g_nl_sk)
		return;

	bnkrn_netlink_kernel_release(g_nl_sk);
	g_nl_sk = NULL;
	pr_info("bnkrn: netlink 通道已关闭 (unit=%d)\n", g_nl_unit);
	g_nl_unit = -1;
}

int bnkrn_nl_unit(void)
{
	return g_nl_unit;
}
