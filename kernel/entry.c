#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/miscdevice.h>
#include <linux/namei.h>
#include <linux/fcntl.h>
#include <linux/set_memory.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/string.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <asm/page.h>
#include <asm/sysreg.h>
#include "comm.h"
#include "modhide.h"
#include "ace.h"
#include "bnkrn_cfg.h"
#include "memory.h"
#include "process.h"
#include "kgsl.h"
#include "gyro.h"
#include "sym.h"
#include "nlcomm.h"
#include "clonebp.h"
#include "pagehook.h"
#include "sharemem.h"
#include "wrpbp.h"
#include "hide.h"
#include "bnkrn_diag.h"
#include "mmuwatch.h"
#include "bnkrn_snap.h"
#include "ptrscan.h"
#include "cond.h"
#include <linux/rcupdate.h>

/* 卸载中标志: 所有 kprobe / perf 回调看到它立刻返回。
 * 定义必须放在 include 之后: 前面用到 bool 会缺类型。 */
bool g_bnkrn_unloading;

/* ================= netlink 客户端鉴权 (v3) =================
 * auth_token=0 (默认) -> 完全不校验, 与旧行为一致。
 * auth_token=<非0> -> 用户态第一条必须是 OP_AUTH(token), 过不了就只回
 * -EACCES, 其它 op 一律不执行。作用是防止同一台机器上别的 root 进程
 * 直接连 netlink unit 就能读写任意进程内存 (DRIVER_PROMPT 八·P3)。
 * 只落在 netlink 通道: misc/ioctl 通道本来就是 0600 root-only。 */
static unsigned long auth_token;
module_param(auth_token, ulong, 0644);
MODULE_PARM_DESC(auth_token, "0=不鉴权(默认); 非0 时用户态必须先 OP_AUTH(token)");

bool bnkrn_auth_required(void)
{
	return READ_ONCE(auth_token) != 0;
}

bool bnkrn_auth_check(u64 token)
{
	unsigned long t = READ_ONCE(auth_token);

	if (!t)
		return true;
	return (u64)t == token;
}

/*
 * entry.c — 通讯通道与 ioctl 分发 (作者: 白柠)
 *
 * 三条通道, 由 module param transport 选择, 默认 3:
 *   3 netlink  —— 内核私有 AF_NETLINK 协议号 (nlcomm.c)。不建节点、不碰
 *                inode/fops/页表、不装 kprobe hook。默认走这条。
 *   2 misc     —— 私有字符设备, 需用户自己 mknod; /dev 下不留节点。
 *   1 i_fop    —— 把 /dev/null inode->i_fop 指向模块内一份 file_operations
 *                副本 (.open 置空阻断 chrdev_open)。该核实测装完约 10 秒
 *                卡死重启, 已降级为诊断用途, 由 hook_level 细分。
 *
 * 为什么不再改 rodata: null_fops 在 .rodata, 该核 rodata 是 2MB block 映射,
 *   改描述符 AP[2] 会让整块 2MB 短暂可写, 真机实测直接卡死重启。
 *
 * 会话: 按 netlink portid 隔离, 每槽独立 refs; 详见 g_slots 定义处。
 */

#define HOOK_PATH "/dev/null"

static struct file_operations *g_null_fops;
static long (*g_null_ioctl)(struct file *, unsigned int, unsigned long);
static int  (*g_null_mmap)(struct file *, struct vm_area_struct *);

/* ---- 会话: 按 netlink portid 隔离 ----
 *
 * 旧实现是 g_sess 全局单例, 两个后果:
 *   1. 多连接时后 BIND 的覆盖前一个, 谁 UNBIND 都把大家的会话拆了 ——
 *      别的连接下一条 op 就拿到 -ENOTCONN(-107), 正是压测报的问题;
 *   2. BIND/UNBIND 与在飞的 op 无锁并发, session_destroy 直接 kfree,
 *      正在用 sess->task 的线程就是 use-after-free, 表现为随机 kpanic。
 *
 * 现在: 每 portid 一个槽, refs 保证 release 不会打到在飞的 op 上。
 */
#define BNKRN_MAX_SESSIONS 32
#define BNKRN_PORT_LEGACY  1u     /* /dev/null ioctl 兼容通道 */

struct bnkrn_sess_slot {
	u32 portid;                   /* 0 = 空槽 */
	struct driver_session *sess;
};

static struct bnkrn_sess_slot g_slots[BNKRN_MAX_SESSIONS];
static DEFINE_SPINLOCK(g_slots_lock);

/* 取会话并加引用。create=true 时槽满则回收一个空闲会话。
 *
 * 注意: session_destroy() 会走到 bnkrn_map_cache_purge() 里的 mutex_lock(),
 * 那是可睡眠的。本函数持有 g_slots_lock 自旋锁, 绝不能在里面销毁 ——
 * 否则就是 scheduling while atomic, 直接 panic。被回收的会话先摘槽,
 * 解锁之后再销毁。
 */
static struct driver_session *sess_get(u32 portid, bool create)
{
	unsigned long flags;
	struct driver_session *ret = NULL;
	struct driver_session *reap = NULL;
	int i, free_slot = -1, idle = -1;

	if (!portid)
		portid = BNKRN_PORT_LEGACY;

	spin_lock_irqsave(&g_slots_lock, flags);
	for (i = 0; i < BNKRN_MAX_SESSIONS; i++) {
		if (g_slots[i].portid == portid && g_slots[i].sess) {
			struct driver_session *cur = g_slots[i].sess;

			if (!READ_ONCE(cur->dead)) {
				atomic_inc(&cur->refs);
				ret = cur;
			}
			goto out;
		}
		if (!g_slots[i].portid && free_slot < 0)
			free_slot = i;
		/* 可回收条件:
		 *   refs==1  —— 只有槽自己持有, 没有 op 在飞
		 *   !bound   —— 没绑定目标进程
		 * 少判 bound 会把别人正在用的绑定会话回收掉, 那条连接
		 * 之后所有请求都变成 -ENOTCONN。 */
		if (g_slots[i].portid && g_slots[i].sess && idle < 0 &&
		    atomic_read(&g_slots[i].sess->refs) == 1 &&
		    !READ_ONCE(g_slots[i].sess->bound))
			idle = i;
	}

	if (!create)
		goto out;

	if (free_slot < 0) {
		if (idle < 0)
			goto out;
		reap = g_slots[idle].sess;
		g_slots[idle].portid = 0;
		g_slots[idle].sess = NULL;
		free_slot = idle;
	}

	ret = session_create();
	if (!ret)
		goto out;
	/* 2 份: 1 份归槽, 1 份给调用方 (sess_get 的契约是返回已加引用的指针)。
	 * 旧写法只置 1, 调用方 sess_put 后 refs 变 0, 回收条件 refs==1 永远
	 * 不成立 -> 槽永久泄漏 -> 32 个槽迅速耗尽, 后续 bind 全 -ENOMEM,
	 * 已绑连接被拖成 -ENOTCONN。 */
	atomic_set(&ret->refs, 2);
	g_slots[free_slot].portid = portid;
	g_slots[free_slot].sess = ret;
out:
	spin_unlock_irqrestore(&g_slots_lock, flags);

	/* 锁外销毁 (可能睡眠) */
	if (reap) {
		WRITE_ONCE(reap->dead, true);
		atomic_set(&reap->refs, 0);
		session_destroy(reap);
	}
	return ret;
}

/* 归还引用; 槽已摘且没人再用时真正释放。
 * 这里同样不能在持锁上下文调用 (会进 session_destroy)。 */
static void sess_put(struct driver_session *sess)
{
	if (!sess)
		return;
	if (atomic_dec_and_test(&sess->refs) && READ_ONCE(sess->dead))
		session_destroy(sess);
}

/* 模块卸载: 清空所有槽。先把指针全部摘下来, 锁外统一销毁。 */
static void sess_destroy_all(void)
{
	unsigned long flags;
	struct driver_session *reap[BNKRN_MAX_SESSIONS];
	int i, n = 0;

	spin_lock_irqsave(&g_slots_lock, flags);
	for (i = 0; i < BNKRN_MAX_SESSIONS; i++) {
		if (g_slots[i].sess)
			reap[n++] = g_slots[i].sess;
		g_slots[i].portid = 0;
		g_slots[i].sess = NULL;
	}
	spin_unlock_irqrestore(&g_slots_lock, flags);

	for (i = 0; i < n; i++) {
		WRITE_ONCE(reap[i]->dead, true);
		atomic_set(&reap[i]->refs, 0);
		session_destroy(reap[i]);
	}
}

/* insmod "bnkrn.ko install_hook=0 → 只解析符号, 不动 rodata, 不装 fops hook。
 * 用于设备上排障: 确认 insmod 本身是否安全。 */
static bool install_hook = true;
module_param(install_hook, bool, 0644);
MODULE_PARM_DESC(install_hook, "install /dev/null fops hook at load time");

/* 回退到 /dev/null i_fop 通道的总闸, 默认关。
 * 这是唯一"按编译期结构体偏移写内核对象指针"的通道: 厂商 config 与 GKI 不一致
 * (CONFIG_IMA / CONFIG_SECURITY_* 会改 struct inode 布局) 时, 按 GKI 偏移写
 * i_fop 是写到别的字段上, 下一次 open /dev/null 直接 panic 重启。 */
static bool allow_fops_hook = false;
module_param(allow_fops_hook, bool, 0644);
MODULE_PARM_DESC(allow_fops_hook,
	"1=允许在 netlink/misc 都失败时回退到改 /dev/null inode->i_fop; 默认 0");

/* 二分定位用: 0=不装, 1=只把 inode->i_fop 指向副本 (handler 保持真 null_fops),
 * 2=额外覆盖 unlocked_ioctl/mmap (完整通道), 3=保留原 .open (纯诊断, 通道不生效)。 */
static int hook_level = 2;
module_param(hook_level, int, 0644);
MODULE_PARM_DESC(hook_level, "0=off 1=fops redirect only 2=redirect+ioctl/mmap 3=keep orig .open");

/* 通讯通道:
 *   3 = 内核 netlink 私有协议 (默认, 无节点, 无 hook)
 *   2 = 私有 misc 字符设备 (需 mknod)
 *   1 = 重定向 /dev/null 的 inode->i_fop (有卡死重启记录) */
static int transport = 3;
module_param(transport, int, 0644);
MODULE_PARM_DESC(transport, "3=netlink 2=misc chardev 1=/dev/null i_fop");

/* 判断 ioctl cmd 是否属于独家操作码 (高 16 位 == 0x574E) */
static inline bool is_bnkrn_cmd(unsigned int cmd)
{
	return (cmd & 0xFFFF0000u) == (BNKRN_OP_BASE & 0xFFFF0000u);
}

/* ---- 说明: null_fops 在 .rodata, 该核是 2MB block 映射, 改描述符 AP[2]
 * 会让整块短暂可写并实测触发卡死重启, 因此装载路径完全不碰 rodata。
 * 通讯通道改为写 /dev/null 的 inode->i_fop (kmalloc 对象, 本就可写)。
 */

/*
 * 批量请求: 用户态传 BATCH_REQUEST 头 + count 个 BATCH_ITEM。
 * 先读头取 count, 再整体复制到内核缓冲后处理。
 */
static long handle_batch(struct driver_session *sess, unsigned long arg, bool is_write)
{
	BATCH_REQUEST head;
	PBATCH_REQUEST req = NULL;
	size_t total;
	long ret = -EINVAL;

	if (copy_from_user(&head, (void __user *)arg, sizeof(head)) != 0)
		return -EFAULT;

	if (head.count == 0 || head.count > 1024)
		return -EINVAL;

	total = sizeof(BATCH_REQUEST) + head.count * sizeof(BATCH_ITEM);
	req = kmalloc(total, GFP_KERNEL);
	if (!req)
		return -ENOMEM;

	if (copy_from_user(req, (void __user *)arg, total) != 0) {
		ret = -EFAULT;
		goto out;
	}

	ret = is_write
		? write_process_memory_batch(sess, req)
		: read_process_memory_batch(sess, req);
out:
	kfree(req);
	return ret;
}

/* netlink 通道与 ioctl 通道共用同一套分发逻辑 */
long bnkrn_dispatch_ioctl(unsigned int cmd, unsigned long arg);

static long dispatch_cmd(unsigned int cmd, unsigned long arg,
			 struct driver_session *sess)
{
	COPY_MEMORY cm;
	MODULE_BASE mb;
	MODE_REQUEST mode_req;
	char name[0x100] = {0};

	/* 需要"已绑定目标会话"的操作。旧代码在未绑定时直接拿 sess->task 去取 mm,
	 * 只要用户态先发一条 READ/MODULE_BASE 就是 NULL deref → 内核 panic。
	 * 这里统一挡在 -ENOTCONN, 不再往下面走。 */
	switch (cmd)
	{
	case OP_READ_MEM: case OP_WRITE_MEM:
	case OP_READ_BATCH: case OP_WRITE_BATCH: case OP_WRITE_BATCH_EX:
	case OP_SET_MODE: case OP_MODULE_BASE:
	case OP_HIDE_FILE:
	/* v3: 快照 / 指针反查都要目标 mm */
	case OP_SNAP_CREATE: case OP_SNAP_TAKE: case OP_SNAP_DIFF:
	case OP_PTRSCAN_START:
		if (!sess || !sess->bound || !sess->task || !sess->task->mm)
			return -ENOTCONN;
		break;
	default:
		break;
	}

	switch (cmd)
	{
	case OP_BIND:
	{
		pid_t pid = (pid_t)arg;
		/* 0/1 与负数都不是合法用户进程: 0 会撞到内核线程, 1 是 init。
		 * 绑定失败就返回 -ESRCH, 绝不把一个没有 mm 的 task 缓存进会话。 */
		if (pid <= 1)
			return -EINVAL;
		/* 打点: BIND 是用户态连接后第一条 op, 一旦它在驱动里炸,
		 * pstore 里能看到这条就知道死在 session_bind 之前还是之后。 */
		pr_info("bnkrn: BIND pid=%d\n", pid);
		if (!sess)
			return -ENOMEM;
		session_bind(sess, pid);
		if (!sess->bound) {
			pr_warn("bnkrn: BIND pid=%d 失败(无 mm 或已退出)\n", pid);
			return -ESRCH;
		}
		pr_info("bnkrn: BIND pid=%d ok\n", pid);
		/* 绑上之后按刷入器配置做反检测/隐藏。
		 * pid 是用户态传进来的, 驱动不自己找游戏。 */
		bnkrncfg_bind_pid(pid);
		return 0;
	}
	case OP_UNBIND:
	{
		/* 只解绑自己这个 portid 的会话: 放掉 task, 会话常驻供重连复用。
		 * session_destroy 不在这里调 —— 别的线程可能还在用它。 */
		session_unbind(sess);
		return 0;
	}
	case OP_SET_MODE:
	{
		if (!sess)
			return -ESRCH;
		if (copy_from_user(&mode_req, (void __user *)arg, sizeof(mode_req)) != 0)
			return -EFAULT;
		if (mode_req.mode > MODE_SAFE)
			return -EINVAL;
		sess->read_mode = mode_req.mode;
		return 0;
	}
	case OP_READ_MEM:
	{
		if (!sess)
			return -ESRCH;
		if (copy_from_user(&cm, (void __user *)arg, sizeof(cm)) != 0)
			return -EFAULT;
		/* 统一上限: 自进程快路径和跨进程路径行为一致,
		 * 超限一律 BNKRN_E_TOOBIG, 不再出现读 -14 / 写 -22 的分裂。 */
		if (!cm.size)
			return BNKRN_E_INVAL;
		if (cm.size > BNKRN_MAX_RW_SIZE)
			return BNKRN_E_TOOBIG;
		if (read_process_memory(sess, cm.addr, (void __user *)cm.buffer, cm.size) == false)
			return -EFAULT;
		return 0;
	}
	case OP_WRITE_MEM:
	{
		if (!sess)
			return -ESRCH;
		if (copy_from_user(&cm, (void __user *)arg, sizeof(cm)) != 0)
			return -EFAULT;
		if (!cm.size)
			return BNKRN_E_INVAL;
		if (cm.size > BNKRN_MAX_RW_SIZE)
			return BNKRN_E_TOOBIG;
		/* v3: 写路径返回 errno (0 / -EACCES / -EIO) */
		return write_process_memory(sess, cm.addr,
					    (const void __user *)cm.buffer, cm.size);
	}
	case OP_READ_BATCH:
		if (!sess)
			return -ESRCH;
		return handle_batch(sess, arg, false);
	case OP_WRITE_BATCH:
		if (!sess)
			return -ESRCH;
		return handle_batch(sess, arg, true);
	case OP_STATS:
	{
		struct bnkrn_map_stats st;

		bnkrn_map_cache_get_stats(&st);
		if (copy_to_user((void __user *)arg, &st, sizeof(st)) != 0)
			return -EFAULT;
		return 0;
	}
	case OP_MODULE_BASE:
	{
		if (!sess)
			return -ESRCH;
		if (copy_from_user(&mb, (void __user *)arg, sizeof(mb)) != 0 ||
		    copy_from_user(name, (void __user *)mb.name, sizeof(name) - 1) != 0)
			return -EFAULT;
		mb.base = get_module_base(sess, name);
		if (copy_to_user((void __user *)arg, &mb, sizeof(mb)) != 0)
			return -EFAULT;
		return 0;
	}
	case OP_HIDE_FILE:
	{
		char hide_path[256] = {0};
		if (copy_from_user(hide_path, (void __user *)arg, sizeof(hide_path) - 1) != 0)
			return -EFAULT;
		return hide_file(hide_path);
	}
	case OP_HIDE_PROCESS:
		return hide_process((pid_t)arg);
	case OP_UNHIDE_ALL:
		return unhide_all();
	case OP_KGSL_HIDE:
		return kgsl_hide_pid((pid_t)arg);
	case OP_KGSL_HOOK:
		return kgsl_hook_install();
	case OP_GYRO_INSTALL:
		/* 刷入器装了 gyro=0: 陀螺仪控制整体关闭, 用户态再调也不放行 */
		if (!bnkrncfg_gyro_on())
			return -EOPNOTSUPP;
		return gyro_install((pid_t)arg);
	case OP_GYRO_REMOVE:
		gyro_remove();
		return 0;
	case OP_GYRO_SET:
	{
		GYRO_REQUEST gr;
		if (copy_from_user(&gr, (void __user *)arg, sizeof(gr)) != 0)
			return -EFAULT;
		gyro_set_velocity(gr.rx, gr.ry, gr.rz);
		return 0;
	}
	case OP_GYRO_ENABLE:
		gyro_set_enabled((bool)arg);
		return 0;
	case OP_GYRO_STOP:
		return gyro_stop();
	case OP_GYRO_RESUME:
		return gyro_resume();

	/* ---- 克隆页断点 (同 VA 双物理页, 不占 BRP/WRP) ---- */
	case OP_CLONEBP_SET:
		return clonebp_set_pid((uint32_t)0, (const void __user *)arg);
	case OP_CLONEBP_REMOVE:
		return clonebp_remove_all(NULL);
	case OP_CLONEBP_GET_CONFIG:
	{
		CLONEBP_CONFIG cfg;

		if (clonebp_get_config(&cfg) != 0)
			return -EINVAL;
		if (copy_to_user((void __user *)arg, &cfg, sizeof(cfg)) != 0)
			return -EFAULT;
		return 0;
	}
	case OP_CLONEBP_GET_RECORDS:
	{
		CLONEBP_RECORDS_REQUEST req;
		CLONEBP_RECORD *recs;
		uint32_t cnt = 0;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (!req.records || req.capacity == 0 || req.capacity > CLONEBP_RECORD_MAX)
			return -EINVAL;
		recs = kcalloc(req.capacity, sizeof(*recs), GFP_KERNEL);
		if (!recs)
			return -ENOMEM;
		if (clonebp_get_records(req.point_index, req.start_index,
					recs, req.capacity, &cnt) != 0) {
			kfree(recs);
			return -EINVAL;
		}
		if (cnt && copy_to_user(req.records, recs, cnt * sizeof(*recs))) {
			kfree(recs);
			return -EFAULT;
		}
		kfree(recs);
		if (req.count_out && copy_to_user(req.count_out, &cnt, sizeof(cnt)))
			return -EFAULT;
		return 0;
	}
	case OP_CLONEBP_CLEAR_RECORDS:
		return clonebp_clear_records(NULL, (int32_t)arg);
	case OP_CLONEBP_REFRESH:
		return clonebp_refresh(NULL);
	case OP_CLONEBP_SET_RECORD:
	{
		CLONEBP_SET_RECORD_REQUEST req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		return clonebp_set_record(req.pid, req.point_index, &req.point);
	}
	case OP_ACE_SET:
		return ace_ctrl_set((const void __user *)arg);
	case OP_ACE_QUERY:
		return ace_ctrl_query((void __user *)arg);
	case OP_PAGE_HOOK:
	{
		PAGE_HOOK_REQUEST req;
		struct mm_struct *mm;
		u8 *kbuf;
		int ret;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (!sess || !sess->bound || !sess->task || !sess->task->mm)
			return -ENOTCONN;
		mm = sess->task->mm;
		if (req.action == PAGE_HOOK_REMOVE)
			return pagehook_remove(mm, req.address);
		if (req.action != PAGE_HOOK_INSTALL)
			return -EINVAL;
		if (!req.patch_buffer || !req.patch_size ||
		    req.patch_size > PAGE_HOOK_PATCH_MAX)
			return -EINVAL;
		kbuf = kmalloc(req.patch_size, GFP_KERNEL);
		if (!kbuf)
			return -ENOMEM;
		if (copy_from_user(kbuf, (void __user *)req.patch_buffer,
				   req.patch_size)) {
			kfree(kbuf);
			return -EFAULT;
		}
		ret = pagehook_install(mm, req.address, kbuf, req.patch_size);
		kfree(kbuf);
		return ret;
	}
	case OP_HOOK_VIEW:
	{
		HOOK_VIEW_REQUEST req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (!sess || !sess->bound || !sess->task || !sess->task->mm)
			return -ENOTCONN;
		return pagehook_set_view(sess->task->mm, req.address, req.view);
	}
	case OP_PAGEHOOK_STAT:
	{
		PAGEHOOK_STAT st;

		pagehook_get_stat(&st);
		if (copy_to_user((void __user *)arg, &st, sizeof(st)))
			return -EFAULT;
		return 0;
	}
	case OP_MEM_ALLOC:
	{
		SHAREMEM_REQUEST req;
		u64 tva = 0, cva = 0, sz = 0;
		int ret;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (!sess || !sess->bound || !sess->task || !sess->task->mm)
			return -ENOTCONN;
		ret = sharemem_alloc(sess->task->mm, current->mm,
				     req.size, req.protection, &tva, &cva, &sz);
		if (ret)
			return ret;
		req.target_address = tva;
		req.caller_address = cva;
		req.allocated_size = sz;
		if (copy_to_user((void __user *)arg, &req, sizeof(req)))
			return -EFAULT;
		return 0;
	}
	case OP_MEM_FREE:
	{
		SHAREMEM_REQUEST req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (!sess || !sess->bound)
			return -ENOTCONN;
		return sharemem_free(sess->task ? sess->task->mm : NULL,
				     req.target_address);
	}
	case OP_CLONEBP_TIMING:
	{
		CLONEBP_TIMING_CONFIG in, out;

		if (copy_from_user(&in, (void __user *)arg, sizeof(in)))
			return -EFAULT;
		if (clonebp_set_timing(&in) != 0)
			return -EINVAL;
		if (clonebp_get_timing(&out) != 0)
			return -EINVAL;
		if (copy_to_user((void __user *)arg, &out, sizeof(out)))
			return -EFAULT;
		return 0;
	}

	/* ---- WRP 数据断点 (观察点 + 命中即写回 + 浮点寄存器) ---- */
	case OP_WRPBP_SET:
		return wrpbp_set_pid((uint32_t)0, (const void __user *)arg);
	case OP_WRPBP_REMOVE:
		return wrpbp_remove();
	case OP_WRPBP_GET_CONFIG:
	{
		WRPBP_CONFIG cfg;

		if (wrpbp_get_config(&cfg) != 0)
			return -EINVAL;
		if (copy_to_user((void __user *)arg, &cfg, sizeof(cfg)) != 0)
			return -EFAULT;
		return 0;
	}
	case OP_WRPBP_GET_RECORDS:
	{
		WRPBP_RECORDS_REQUEST req;
		HWBP_RECORD *recs;
		uint32_t cnt = 0;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		if (!req.records || req.capacity == 0 || req.capacity > WRPBP_RECORD_MAX)
			return -EINVAL;
		recs = kcalloc(req.capacity, sizeof(*recs), GFP_KERNEL);
		if (!recs)
			return -ENOMEM;
		if (wrpbp_get_records(req.point_index, req.start_index,
				      recs, req.capacity, &cnt) != 0) {
			kfree(recs);
			return -EINVAL;
		}
		if (cnt && copy_to_user(req.records, recs, cnt * sizeof(*recs))) {
			kfree(recs);
			return -EFAULT;
		}
		kfree(recs);
		if (req.count_out && copy_to_user(req.count_out, &cnt, sizeof(cnt)))
			return -EFAULT;
		return 0;
	}
	case OP_WRPBP_SET_VEC:
	{
		WRPBP_VEC_REQUEST req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		return wrpbp_set_vec(req.point_index, req.enable, req.x, req.y,
				     req.z, req.mask);
	}
	case OP_WRPBP_SET_FREGS:
	{
		WRPBP_FREGS_REQUEST req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		return wrpbp_set_fregs(&req);
	}
	case OP_WRPBP_CLEAR_RECORDS:
		return wrpbp_clear_records((int32_t)arg);

	/* ================= v3 扩展 (0x60..0x6F) ================= */

	case OP_WRITE_BATCH_EX:
	{
		BATCH_EX_REQUEST head;
		PBATCH_EX_REQUEST req;
		size_t total;
		long ret;

		if (!sess)
			return -ESRCH;
		if (copy_from_user(&head, (void __user *)arg, sizeof(head)))
			return -EFAULT;
		if (head.count == 0 || head.count > BNKRN_BATCH_EX_MAX_ITEMS)
			return -EINVAL;

		total = sizeof(BATCH_EX_REQUEST) +
			(size_t)head.count * sizeof(BATCH_ITEM_EX);
		req = kmalloc(total, GFP_KERNEL);
		if (!req)
			return -ENOMEM;
		if (copy_from_user(req, (void __user *)arg, total)) {
			kfree(req);
			return -EFAULT;
		}
		ret = write_process_memory_batch_ex(sess, req);
		/* 每项 status + 汇总都要回给用户态, 所以整块 copy back */
		if (ret == 0 && copy_to_user((void __user *)arg, req, total))
			ret = -EFAULT;
		kfree(req);
		return ret;
	}

	/* ---- 内存差异快照 ---- */
	case OP_SNAP_CREATE:
	{
		struct mm_struct *mm = bnkrn_session_mm(sess);
		long ret;

		if (!mm)
			return -ESRCH;
		ret = bnkrnsnap_create(mm, arg);
		bnkrn_session_mm_put(mm);
		return ret;
	}
	case OP_SNAP_TAKE:
	{
		struct mm_struct *mm = bnkrn_session_mm(sess);
		long ret;

		if (!mm)
			return -ESRCH;
		ret = bnkrnsnap_take(mm, arg);
		bnkrn_session_mm_put(mm);
		return ret;
	}
	case OP_SNAP_DIFF:
	{
		struct mm_struct *mm = bnkrn_session_mm(sess);
		long ret;

		if (!mm)
			return -ESRCH;
		ret = bnkrnsnap_diff(mm, arg);
		bnkrn_session_mm_put(mm);
		return ret;
	}
	case OP_SNAP_DESTROY:
		return bnkrnsnap_destroy(arg);
	case OP_SNAP_INFO:
		return bnkrnsnap_info(arg);

	/* ---- 指针反查 (异步, 跑在 system_wq) ---- */
	case OP_PTRSCAN_START:
	{
		struct mm_struct *mm = bnkrn_session_mm(sess);
		long ret;

		if (!mm)
			return -ESRCH;
		ret = ptrscan_start(mm, arg);   /* 成功时 mm 引用转交扫描器 */
		if (ret)
			bnkrn_session_mm_put(mm);
		return ret;
	}
	case OP_PTRSCAN_GET:
		return ptrscan_get(arg);
	case OP_PTRSCAN_STOP:
		return ptrscan_stop();

	/* ---- 诊断旁路 ---- */
	case OP_DIAG:
		return bnkrndiag_ctrl(arg);
	case OP_DIAG_TRACE:
		return bnkrndiag_trace(arg);
	case OP_DIAG_DUMP:
		return bnkrndiag_dump(arg);

	/* ---- netlink 鉴权 (auth_token=0 时恒过) ---- */
	case OP_AUTH:
	{
		bool ok = bnkrn_auth_check((u64)arg);

		if (!ok)
			bnkrndiag_cnt(BNKRN_CNT_AUTH_FAIL, 1);
		return ok ? 0 : -EACCES;
	}

	/* ---- 隐藏上限 ---- */
	case OP_HIDE_CFG:
		return hide_cfg(arg);

	/* ---- 断点条件 / 动作 ---- */
	case OP_BP_COND:
	{
		BNKRN_BP_COND_REQUEST req;

		if (copy_from_user(&req, (void __user *)arg, sizeof(req)))
			return -EFAULT;
		return bnkrn_cond_set(&req);
	}

	/* ---- 手动缓存失效 ---- */
	case OP_CACHE_FLUSH:
	{
		unsigned int flags = (unsigned int)arg;

		if (flags & BNKRN_FLUSH_TR)
			bnkrn_mmuwatch_bump();
		if (flags & BNKRN_FLUSH_MAP)
			bnkrn_map_cache_purge();
		return 0;
	}

	/* ================ v4 号段 ================ */

	/* 协议自描述: 版本 / 能力位图 / 上限 / 序号规则。
	 * 客户端连上先发这条, 不用靠试错判断驱动支持什么。 */
	case OP_QUERY:
	{
		BNKRN_QUERY_REQUEST q;

		if (copy_from_user(&q, (void __user *)arg, sizeof(q)))
			return -EFAULT;
		if (q.magic != BNKRN_QUERY_MAGIC)
			return BNKRN_E_INVAL;

		q.proto_ver  = BNKRN_PROTO_VERSION;
		q.op_first   = 0x01;
		q.op_last    = 0x74;
		q.max_xfer   = BNKRN_MAX_RW_SIZE;   /* 与读写的硬上限一致 */
		q.max_batch  = BNKRN_BATCH_EX_MAX;
		q.seq_rule   = BNKRN_SEQ_ECHO;
		q.pid_self   = current->tgid;
		q.flags      = 0;
		if (bnkrn_auth_required())
			q.flags |= 1u;               /* bit0: 需要 AUTH (调用方自己看是否已握手) */
		if (bnkrn_modhide_state())
			q.flags |= 2u;               /* bit1: 模块已隐藏 */

		q.want_caps = BNKRN_CAP_MEM_RW | BNKRN_CAP_MEM_BATCH |
			      BNKRN_CAP_MEM_BATCH_EX | BNKRN_CAP_WRITE_GUARD |
			      BNKRN_CAP_WRITE_VERIFY | BNKRN_CAP_SNAP |
			      BNKRN_CAP_PTRSCAN | BNKRN_CAP_DIAG | BNKRN_CAP_BP_COND |
			      BNKRN_CAP_CLONEBP | BNKRN_CAP_PAGEHOOK |
			      BNKRN_CAP_MODHIDE | BNKRN_CAP_GYRO | BNKRN_CAP_ACE |
			      BNKRN_CAP_HIDE | BNKRN_CAP_AUTH |
			      BNKRN_CAP_EL0T_SHARED;
		strscpy(q.ver, BNKRN_DRIVER_VERSION, sizeof(q.ver));

		if (copy_to_user((void __user *)arg, &q, sizeof(q)))
			return -EFAULT;
		return 0;
	}

	/* 模块自隐藏: 摘 module 链表 + /sys/module */
	case OP_MODULE_HIDE:
		return bnkrn_modhide_init();
	case OP_MODULE_SHOW:
		return bnkrn_modhide_restore();
	case OP_MODULE_STATE:
		return bnkrn_modhide_state();

	/* 批量读 + 逐项结果: 一个地址失败不影响其它项,
	 * 每项回 actual_len 和 err, 桥层不用再把整批判成 EIO。
	 *
	 * 与 OP_WRITE_BATCH_EX 同构: 请求结构整块 copy 到内核缓冲,
	 * items[i].buf 才是真正的用户态数据缓冲。绝不能直接解引用
	 * 用户指针 —— 那会在内核里裸访用户空间, 缺页时没有 uaccess
	 * 保护, 直接 panic。 */
	case OP_READ_BATCH_EX:
	{
		BNKRN_BATCH_REQUEST_EX head;
		PBNKRN_BATCH_REQUEST_EX req;
		size_t total;
		long ret;

		if (!sess || !sess->bound)
			return -ENOTCONN;
		if (copy_from_user(&head, (void __user *)arg, sizeof(head)))
			return -EFAULT;
		if (head.count == 0 || head.count > BNKRN_BATCH_EX_MAX)
			return BNKRN_E_NOSPC;

		total = sizeof(BNKRN_BATCH_REQUEST_EX) +
			(size_t)head.count * sizeof(BNKRN_BATCH_ITEM_EX);
		req = kmalloc(total, GFP_KERNEL);
		if (!req)
			return BNKRN_E_NOMEM;
		if (copy_from_user(req, (void __user *)arg, total)) {
			kfree(req);
			return -EFAULT;
		}

		ret = read_process_memory_batch_ex(sess, req);

		/* 每项 out_len/err + 汇总都要回给用户态 */
		if (copy_to_user((void __user *)arg, req, total) && ret == 0)
			ret = -EFAULT;
		kfree(req);
		return ret;
	}

	default:
		return -ENOTTY;
	}
}

/* 计时 + 统计包装: 所有通道 (netlink / ioctl / misc) 都经过这里,
 * 所以 OP_DIAG 里的每 op 计数覆盖全部入口。 */
static long dispatch_ioctl(unsigned int cmd, unsigned long arg, u32 portid)
{
	u64 t0 = bnkrndiag_now();
	struct driver_session *sess;
	long ret;

	sess = sess_get(portid, true);
	if (!sess) {
		bnkrndiag_op((u32)cmd, -ENOMEM, bnkrndiag_now() - t0, arg);
		return -ENOMEM;
	}
	ret = dispatch_cmd(cmd, arg, sess);
	sess_put(sess);

	bnkrndiag_op((u32)cmd, ret, bnkrndiag_now() - t0, arg);
	return ret;
}

/* /dev/null ioctl 兼容通道: 固定用 legacy 端口 */
long bnkrn_dispatch_ioctl(unsigned int cmd, unsigned long arg)
{
	return dispatch_ioctl(cmd, arg, BNKRN_PORT_LEGACY);
}

/* netlink 入口: 按真实 portid 隔离会话, 协议号校验由 nlcomm.c 完成 */
long bnkrn_dispatch_port(unsigned int cmd, unsigned long arg, u32 portid)
{
	return dispatch_ioctl(cmd, arg, portid);
}

/* hook 后的 ioctl: 独家 opcode 走 dispatch, 其余走 null 原行为 */
static long hooked_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	if (!is_bnkrn_cmd(cmd)) {
		if (g_null_ioctl)
			return g_null_ioctl(file, cmd, arg);
		return -ENOTTY;
	}
	return dispatch_ioctl(cmd, arg, BNKRN_PORT_LEGACY);
}

static int hooked_mmap(struct file *file, struct vm_area_struct *vma)
{
	uintptr_t target_va;

	(void)file;
	{
		struct driver_session *ls = sess_get(BNKRN_PORT_LEGACY, false);
		bool ok = ls && ls->bound;

		if (ls)
			sess_put(ls);
		if (!ok)
			return -ESRCH;
	}

	target_va = (uintptr_t)(vma->vm_pgoff << PAGE_SHIFT);
	{
		struct driver_session *ls = sess_get(BNKRN_PORT_LEGACY, false);
		long r;

		if (!ls)
			return -ESRCH;
		r = mmap_process_memory(ls, vma, target_va,
					vma->vm_end - vma->vm_start);
		sess_put(ls);
		return r;
	}
}

/* ---- transport=2: 私有 misc 字符设备, 不碰 /dev/null 也不碰 rodata ---- */
static const struct file_operations g_bnkrn_dev_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = hooked_ioctl,
	.mmap = hooked_mmap,
};

static struct miscdevice g_bnkrn_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "bnkrnc",
	.fops = &g_bnkrn_dev_fops,
	.mode = 0600,
};

static int bnkrn_misc_install(void)
{
	int ret = bnkrn_misc_register(&g_bnkrn_misc);

	if (ret) {
		printk(KERN_ERR "bnkrn: misc_register 失败 %d\n", ret);
		return ret;
	}
	printk(KERN_INFO "bnkrn: misc 设备已注册 name=%s minor=%u, 用户态 mknod PATH c 10 %u\n",
	       g_bnkrn_misc.name, g_bnkrn_misc.minor, g_bnkrn_misc.minor);
	return 0;
}

static void bnkrn_misc_remove(void)
{
	if (!g_bnkrn_misc.this_device)
		return;
	bnkrn_misc_deregister(&g_bnkrn_misc);
	printk(KERN_INFO "bnkrn: misc 设备已注销\n");
}

/* ------------------------------------------------------------------
 * 通讯通道: 改 /dev/null 的 inode->i_fop 指向本模块内的 fops 副本。
 *
 * 为什么不改 null_fops 本身: null_fops 在 .rodata, 该核 rodata 是 2MB
 * block 映射, 改 block 描述符 AP[2] 会让整块 2MB 短暂可写, 实测触发
 * 卡死重启。inode 与 struct cdev 都是 kmalloc 对象, 字段本就可写。
 *
 * 字符设备 inode->i_fop 本来是 def_chr_fops (只有 .open = chrdev_open),
 * open 时 chrdev_open 用 inode->i_cdev->ops (= memory_fops) 的 .open
 * 调 memory_open, 再 replace_fops 换成真正的 null_fops。
 * 所以副本必须:
 *   1. 内容取 filp_open 之后的 f->f_op (此时已是真 null_fops 的 read/write/llseek)
 *   2. .open 置 NULL → chrdev_open 不被调用, 不会被换回真 null_fops
 *   3. 只覆盖 unlocked_ioctl / mmap
 * 全程只写 inode->i_fop 一个指针与本模块 .data, 不碰页表、不碰 rodata。
 * ------------------------------------------------------------------ */
static struct file_operations g_bnkrn_fops;
static const struct file_operations *g_inode_fop_orig; /* 原 inode->i_fop, 卸载恢复 */
static struct inode *g_null_inode;

static void hook_remove(void);

static int hook_install(void)
{
	const struct file_operations *real_fops;
	struct inode *inode;
	struct file *f;
	int ret = 0;

	f = bnkrn_filp_open(HOOK_PATH, O_RDONLY, 0);
	if (IS_ERR(f)) {
		ret = PTR_ERR(f);
		printk(KERN_ERR "bnkrn: filp_open %s failed %d\n", HOOK_PATH, ret);
		return ret;
	}

	inode = f->f_inode;
	/* 打开过的 /dev/null: f_op 已经过 memory_open 换成真正的 null_fops */
	real_fops = f->f_op;
	if (!inode || !real_fops) {
		printk(KERN_ERR "bnkrn: 取不到 %s 的 fops/inode\n", HOOK_PATH);
		filp_close(f, NULL);
		return 0;
	}

	g_null_fops = (struct file_operations *)real_fops;
	g_null_ioctl = real_fops->unlocked_ioctl;
	g_null_mmap  = real_fops->mmap;

	memcpy(&g_bnkrn_fops, real_fops, sizeof(g_bnkrn_fops));
	/* hook_level 3 = 纯诊断档: 保留原 .open, 让 chrdev_open 照常跑
	 * (fops 会被换回真 null_fops, 通道不生效), 只留 inode 指向我们的副本。
	 * 用来判断 '卡死重启' 是 .open 被跳过造成的, 还是重定向本身造成的。 */
	if (hook_level != 3)
		g_bnkrn_fops.open = NULL; /* 阻断 chrdev_open, 保住本 fops */
	if (hook_level >= 2) {
		g_bnkrn_fops.unlocked_ioctl = hooked_ioctl;
		g_bnkrn_fops.mmap = hooked_mmap;
	} else if (hook_level == 1) {
		printk(KERN_INFO "bnkrn: hook_level=1, 只重定向 fops, 不覆盖 ioctl/mmap\n");
	} else if (hook_level == 3) {
		printk(KERN_INFO "bnkrn: hook_level=3, 保留原 .open, 通道不生效(仅诊断)\n");
	}
	/* owner 必须为 NULL: 置 THIS_MODULE 的话, 系统里任何 exec 到 /dev/null
	 * 的进程都会持一个模块引用, rmmod 永远 EBUSY。
	 * 代价: 卸载后, 已存在的 /dev/null fd 若再发 ioctl 会跳进已释放内存。
	 * read/write 指向内核真函数, 不受影响; 实际只有本 loader 会发 ioctl,
	 * 卸载即退出, 不触发。 */
	g_bnkrn_fops.owner = NULL;

	g_inode_fop_orig = inode->i_fop;
	g_null_inode = inode;

	/* 单指针赋值, arm64 8 字节对齐写原子 */
	WRITE_ONCE(inode->i_fop, &g_bnkrn_fops);

	printk(KERN_INFO "bnkrn: i_fop hooked inode=%px orig=%px real=%px new=%px\n",
	       inode, g_inode_fop_orig, real_fops, &g_bnkrn_fops);

	filp_close(f, NULL);

	if (hook_level == 3) {
		printk(KERN_INFO "bnkrn: hook_level=3 诊断档, 跳过自检 (通道本就不生效)\n");
		return 0;
	}

	/* 自检: 重新打开 /dev/null, 必须落到我们的 fops 上; 否则立刻回滚,
	 * 绝不把错误状态留在系统里 (这是上一轮留下野 f_op 的教训)。 */
	f = bnkrn_filp_open(HOOK_PATH, O_RDONLY, 0);
	if (IS_ERR(f)) {
		printk(KERN_ERR "bnkrn: 自检 filp_open 失败 %ld, 回滚\n", PTR_ERR(f));
		hook_remove();
		return 0;
	}
	if (f->f_op != &g_bnkrn_fops) {
		printk(KERN_ERR "bnkrn: 自检未命中 (f_op=%px), 回滚\n",
		       (void *)f->f_op);
		filp_close(f, NULL);
		hook_remove();
		return 0;
	}
	filp_close(f, NULL);
	printk(KERN_INFO "bnkrn: 自检通过, /dev/null 已指向 bnkrn fops\n");
	return 0;
}

static void hook_remove(void)
{
	struct file *f;

	if (!g_null_fops || !g_inode_fop_orig)
		return;

	/* 重新打开取当前 inode, 不依赖保存的 inode 指针 (可能被回收) */
	f = bnkrn_filp_open(HOOK_PATH, O_RDONLY, 0);
	if (IS_ERR(f)) {
		printk(KERN_ERR "bnkrn: 恢复失败 filp_open %ld —— 卸载前必须重启\n",
		       PTR_ERR(f));
		return; /* 保留 g_inode_fop_orig, 不置空, 让下次卸载再试 */
	}

	if (f->f_inode)
		WRITE_ONCE(f->f_inode->i_fop, g_inode_fop_orig);
	filp_close(f, NULL);

	printk(KERN_INFO "bnkrn: i_fop restored\n");
	g_null_inode = NULL;
	g_inode_fop_orig = NULL;
	g_null_fops = NULL;
}

/* 加载横幅 (block font "bnnb")。
 * 6 行方块字, 与刷入器 banner() 逐字一致: 换名后两边都得是同一个字。 */
static void bnkrn_banner(void)
{
	printk(KERN_INFO "\n"
	       "██╗                                  ██╗      \n"
	       "██║                                  ██║      \n"
	       "██████╗    ███╗   ██╗   ███╗   ██╗   ██████╗  \n"
	       "██╔══██╗   ████╗  ██║   ████╗  ██║   ██╔══██╗ \n"
	       "██║  ██║   ██╔██╗ ██║   ██╔██╗ ██║   ██║  ██║ \n"
	       "██████╔╝   ██║╚██╗██║   ██║╚██╗██║   ██████╔╝ \n"
	       "╚═════╝    ╚═╝ ╚═╝╚═╝   ╚═╝ ╚═╝╚═╝   ╚═════╝  \n"
	       "  BNKRN  channel @bnstr\n");
}

static int __init driver_entry(void)
{
	int ret;

	/* 加载横幅: 与刷入器 console 里同一套 block font ("bnnb")。
	 * dmesg 是"驱动被加载"这件事本身的记录点, 两边看到的是同一个字。 */
	bnkrn_banner();

	printk("[+] bnkrn driver_entry");
	printk(KERN_INFO "bnkrn: build by白柠 | transport=%d hook_level=%d install_hook=%d\n",
	       transport, hook_level, (int)install_hook);
	/* 编译期结构体偏移打点。
	 * 厂商内核的 config 会改 struct task_struct / struct inode 的布局,
	 * 而本模块里 task->mm、current->mm->task_size、inode->i_fop 都是按
	 * 编译期偏移直接取字段的。这两个数一比就知道偏移对不对:
	 *   task_struct.mm 在设备 BTF 里的值  vs  这里打出来的值
	 * 不一致就必须改成走导出函数(get_task_mm / get_pid_task), 不能再碰字段。 */
	printk(KERN_INFO "bnkrn: layout task_struct={size=%zu mm=%zu usage=%zu pid=%zu comm=%zu} inode={size=%zu i_fop=%zu} mm_struct={size=%zu task_size=%zu}\n",
	       sizeof(struct task_struct),
	       offsetof(struct task_struct, mm),
	       offsetof(struct task_struct, usage),
	       offsetof(struct task_struct, pid),
	       offsetof(struct task_struct, comm),
	       sizeof(struct inode),
	       offsetof(struct inode, i_fop),
	       sizeof(struct mm_struct),
	       offsetof(struct mm_struct, task_size));
	printk(KERN_INFO "bnkrn: layout2 mm_struct.pgd=%zu  (编译期值; 设备侧真值用 tools/btf_offsets.py 量)\n",
	       offsetof(struct mm_struct, pgd));
	ret = bnkrn_sym_init();
	if (ret)
		return ret;

	/* 诊断旁路最先起: 后面每个模块的 COUNT / WARN 都要落到它里面 */
	bnkrndiag_init();
	/* VA->PA 缓存 generation 失效监视 (挂不上就退回 TTL, 不影响功能) */
	bnkrn_mmuwatch_init();
	bnkrn_cond_init();
	bnkrnsnap_module_init();
	ptrscan_module_init();

	/* 刷入器配置: 反 ACE 各项默认全开, 目标进程由内核自己扫 task 绑定。
	 * 放在 sym_init 之后 —— 它要用 kallsyms 和 ace/kgsl 的入口。 */
	bnkrncfg_init();

	/* clonebp 的 g_cb_points 必须无条件初始化: transport 默认 3 时
	 * 不走 transport==0 分支, 若只在分支里 init, g_cb_points 保持 NULL,
	 * clonebp_set -> cb_alloc_point 解引用 NULL -> OOPS/看门狗重启。 */
	sharemem_module_init();
	pagehook_module_init();
	if (clonebp_module_init() != 0)
		pr_err("[bnkrn] clonebp init failed\n");
	wrpbp_module_init();
	printk("[+] bnkrn: -wrpbp\n");

	/* 通道建立只由 transport 决定, 与 install_hook / hook_level 无关。
	 * 以前这里把 install_hook=0 也当成"什么都不建", 结果用户按建议关 hook 做对照,
	 * 连 netlink 通道一起没了, 用户态永远连不上。 */
	if (transport == 0) {
		printk(KERN_INFO "bnkrn: transport=0, 只做符号解析, 不建通道\n");
		if (ace_init() != 0)
			pr_warn("[bnkrn] ace init failed\n");
		return 0;
	}
	if (!install_hook || hook_level <= 0)
		printk(KERN_INFO "bnkrn: install_hook=%d hook_level=%d → 只跳过 hook, 通道照建\n",
		       (int)install_hook, hook_level);

	if (transport == 3) {
		ret = bnkrn_nl_install();
		if (!ret)
			return 0;
		printk(KERN_WARNING "bnkrn: netlink 通道失败 %d, 回退 transport=2 (misc)\n", ret);
		transport = 2;
	}

	if (transport == 2) {
		ret = bnkrn_misc_install();
		if (!ret)
			return 0;
		if (!allow_fops_hook) {
			/* 不默认回退到 fops hook: 那是唯一会按编译期结构体偏移
			 * 写内核对象指针的通道, 厂商 config 一改偏移就写飞。 */
			printk(KERN_WARNING "bnkrn: misc 通道失败 %d, 且 allow_fops_hook=0, "
			       "不回退 transport=1 (模块已加载但无通道)\n", ret);
			return 0;
		}
		printk(KERN_WARNING "bnkrn: misc 通道失败 %d, 回退 transport=1 (/dev/null)\n", ret);
		transport = 1;
	}

	if (transport == 1) {
		ret = hook_install();
		if (ret) {
			bnkrn_sym_exit();
			return ret;
		}
		if (!g_null_fops)
			printk(KERN_WARNING "bnkrn: 已加载但通讯通道未建立, 见上方报错\n");
	}

	return 0;
}

static void __exit driver_unload(void)
{
	/* 卸载一开始就把所有探针关掉: 探针只要还在跑, 就会在别的 CPU 上
	 * 进到本模块的函数里, 而这些函数马上要被 unregister/free 掉。
	 * 这是 rmmod 卡死 (等 RCU 等到看门狗) 和重启 (探针跳到已释放
	 * 的 text) 的直接来源。 */
	WRITE_ONCE(g_bnkrn_unloading, true);
	synchronize_rcu();
	printk("[+] bnkrn: unload start\n");
	/* 指针反查跑在 system_wq 上: 先停它并等它退出, 否则它还能在内存模块
	 * 释放之后继续调 bnkrn_read_process_va。 */
	ptrscan_module_exit();
	printk("[+] bnkrn: -ptrscan\n");
	bnkrnsnap_module_exit();
	printk("[+] bnkrn: -snap\n");
	bnkrn_cond_exit();
	bnkrn_mmuwatch_exit();
	printk("[+] bnkrn: -mmuwatch\n");
	bnkrncfg_exit();
	printk("[+] bnkrn: -cfg\n");
	/* hide.c 的 kp_filldir 在 bnkrncfg_init 里因 hide_driver/oppo 后门被注册,
	 * bnkrncfg_exit 只清 g_bound_tgid 不摘它。这里必须 unregister, 否则模块
	 * text 释放后 filldir64 的 kprobe 还指向已释放的 handler, 下一次任何进程
	 * 列目录(getdents64)即 OOPS 重启。hide_driver/hide_pid 默认全开,
	 * 每次 insmod 必注册, 所以 rmmod 是必现的。 */
	unhide_all();
	printk("[+] bnkrn: -hide\n");
	ace_exit();
	printk("[+] bnkrn: -ace\n");
	sharemem_module_exit();
	pagehook_module_exit();
	clonebp_module_exit();
	printk("[+] bnkrn: -clonebp\n");
	wrpbp_module_exit();
	printk("[+] bnkrn: -wrpbp\n");

	printk("[+] bnkrn driver_unload");
	gyro_remove();
	printk("[+] bnkrn: -gyro\n");
	kgsl_hook_remove();
	printk("[+] bnkrn: -kgsl\n");
	printk("[+] bnkrn: wait rcu\n");
	synchronize_rcu();
	bnkrn_nl_remove();
	printk("[+] bnkrn: -nl\n");
	bnkrn_map_cache_purge();
	printk("[+] bnkrn: -maps\n");
	bnkrn_misc_remove();
	printk("[+] bnkrn: -misc\n");
	hook_remove();
	printk("[+] bnkrn: -hook\n");
	sess_destroy_all();
	printk("[+] bnkrn: -sess\n");
	bnkrn_sym_exit();
	bnkrndiag_exit();
	printk("[+] bnkrn: unload done\n");
}

module_init(driver_entry);
module_exit(driver_unload);

MODULE_DESCRIPTION("BNKRN Linux driver - kernel driver for all devices.");
MODULE_LICENSE("GPL");
MODULE_AUTHOR("白柠");
MODULE_AUTHOR("TomieNian-阿念");
MODULE_VERSION("v1");
