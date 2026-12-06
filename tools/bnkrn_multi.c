/*
 * bnkrn_multi.c — 复现测试报告里的三个问题, 验证修复
 *
 * 用法: su -c "./bnkrn_multi <target_pid>"
 *
 * 覆盖:
 *   A. 多连接并发 + 活跃 I/O 期间连接增删  (报告的 -107 场景)
 *   B. 大小边界: 16384 应成功, 16385 应统一返回 -7 (E2BIG)
 *   C. 反复 BIND/UNBIND 与在飞 I/O 并发     (报告的 kpanic 场景)
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <linux/netlink.h>

#define NL_MAGIC   0x574E4C31u
#define NL_MAGIC4  0x574E4C34u
#define OP_BASE    0x574E0000u
#define OP_BIND    (OP_BASE + 0x01)
#define OP_UNBIND  (OP_BASE + 0x02)
#define OP_READ    (OP_BASE + 0x03)
#define OP_WRITE   (OP_BASE + 0x04)
#define OP_QUERY   (OP_BASE + 0x70)

struct nl_msg {
	uint32_t magic;
	uint32_t op;
	uint64_t arg;
	int64_t  result;
	uint32_t seq;
	uint32_t flags;
};

struct copy_mem {
	int32_t  pid;
	uint32_t pad;
	uint64_t addr;
	uint64_t buffer;
	uint64_t size;
};

struct query {
	uint32_t magic;
	uint32_t caps;
	uint32_t proto;
	uint32_t op_first;
	uint32_t op_last;
	uint32_t max_xfer;
	uint32_t max_batch;
	uint32_t seq_rule;
	uint32_t pid_self;
	uint32_t flags;
	char     ver[32];
};

#define QMAGIC 0xB4E0A001u

static int open_unit(int *unit_out)
{
	int u, fd;
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };

	for (u = 29; u <= 35; u++) {
		fd = socket(AF_NETLINK, SOCK_RAW, u);
		if (fd < 0)
			continue;
		if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			close(fd);
			continue;
		}
		{
			struct timeval tv = { 4, 0 };

			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		}
		*unit_out = u;
		return fd;
	}
	return -1;
}

static long call(int fd, uint32_t op, uint64_t arg)
{
	char buf[sizeof(struct nlmsghdr) + sizeof(struct nl_msg)];
	struct nlmsghdr *nh = (struct nlmsghdr *)buf;
	struct nl_msg *m;
	struct sockaddr_nl k = { .nl_family = AF_NETLINK };
	ssize_t n;

	memset(buf, 0, sizeof(buf));
	nh->nlmsg_len = NLMSG_LENGTH(sizeof(*m));
	nh->nlmsg_seq = 1;
	m = (struct nl_msg *)NLMSG_DATA(nh);
	m->magic = NL_MAGIC4;
	m->op = op;
	m->arg = arg;
	m->seq = 1;

	if (sendto(fd, buf, nh->nlmsg_len, 0, (struct sockaddr *)&k, sizeof(k)) < 0)
		return -errno;
	n = recv(fd, buf, sizeof(buf), 0);
	if (n <= 0)
		return -errno;
	{
		struct nlmsghdr *rn = (struct nlmsghdr *)buf;
		struct nl_msg *rm = (struct nl_msg *)NLMSG_DATA(rn);

		return (long)rm->result;
	}
}

/* ---- 共享状态 ---- */
static volatile int g_stop;
static int g_pid;
static volatile long g_io_ok, g_io_fail, g_io_107;
static volatile long g_bind_ok, g_bind_fail;
static uint64_t g_page;
static char g_stage = 'a';
static void *g_self_pg;

/* 线程: 持续在一个连接上做读写 */
static void *io_worker(void *arg)
{
	int fd = *(int *)arg;
	uint32_t v = 0x12345678;
	char buf[4];

	while (!g_stop) {
		long r = call(fd, OP_READ, (uint64_t)&(struct copy_mem){
				.pid = g_pid, .addr = g_page, .buffer = (uint64_t)buf, .size = 4 });

		if (r == 0)
			g_io_ok++;
		else if (r == -107)
			g_io_107++;
		else
			g_io_fail++;

		r = call(fd, OP_WRITE, (uint64_t)&(struct copy_mem){
				.pid = g_pid, .addr = g_page, .buffer = (uint64_t)&v, .size = 4 });
		if (r == 0)
			g_io_ok++;
		else if (r == -107)
			g_io_107++;
		else
			g_io_fail++;
	}
	return NULL;
}

/* 线程: 不断新建/销毁连接 (模拟报告里的"活跃 I/O 期间连接增删") */
static void *churn_worker(void *arg)
{
	(void)arg;
	while (!g_stop) {
		int unit, fd = open_unit(&unit);

		if (fd < 0)
			continue;
		{
			long br = call(fd, OP_BIND, (uint64_t)g_pid);

			if (br == 0)
				g_bind_ok++;
			else {
				g_bind_fail++;
				if (g_bind_fail <= 5)
					printf("  churn bind ret=%ld\n", br);
			}
		}
		usleep(2000);
		call(fd, OP_UNBIND, 0);
		close(fd);
		usleep(1000);
	}
	return NULL;
}

static uintptr_t find_page(int pid)
{
	char path[128], line[512];
	FILE *f;
	uintptr_t got = 0;

	snprintf(path, sizeof(path), "/proc/%d/maps", pid);
	f = fopen(path, "r");
	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		unsigned long a, b;
		char perm[8];

		if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) == 3 &&
		    perm[0] == 'r' && perm[1] == 'w' && (b - a) >= 0x4000) {
			got = (uintptr_t)a;
			break;
		}
	}
	fclose(f);
	return got;
}

int main(int argc, char **argv)
{
	int unit, fd;
	long r;
	struct query q;

	if (argc < 2) {
		fprintf(stderr, "用法: %s <pid>\n", argv[0]);
		return 2;
	}
	g_pid = atoi(argv[1]);
	{
		const char *st = (argc > 2) ? argv[2] : "all";

		g_stage = st[0];
	}

	fd = open_unit(&unit);
	if (fd < 0) {
		fprintf(stderr, "找不到 bnkrn netlink 通道\n");
		return 1;
	}
	printf("通道 unit=%d\n", unit);

	/* ---- 0. 协议/上限 ---- */
	memset(&q, 0, sizeof(q));
	q.magic = QMAGIC;
	r = call(fd, OP_QUERY, (uint64_t)&q);
	if (r == 0)
		printf("驱动 %s 协议 v%u  能力 0x%08x  max_xfer=%u  max_batch=%u\n",
		       q.ver, q.proto, q.caps, q.max_xfer, q.max_batch);
	else
		printf("OP_QUERY ret=%ld\n", r);

	/* A/C 段用自进程内存: bind 自己走 sessions 的自进程快路径,
	 * 地址一定 fault in, 能把"多连接隔离"这一点单独验出来。 */
	{
		void *self_pg = mmap(NULL, 65536, PROT_READ | PROT_WRITE,
				     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (self_pg == MAP_FAILED) {
			fprintf(stderr, "mmap 失败\n");
			return 1;
		}
		memset(self_pg, 0x5A, 65536);
		g_page = (uint64_t)(uintptr_t)self_pg;
		g_self_pg = self_pg;
	}
	(void)find_page;
	if (!g_page) {
		fprintf(stderr, "目标进程没有 >=16KB 的可写页\n");
		return 1;
	}
	printf("基准页 0x%lx\n", (unsigned long)g_page);

	/* ---- B. 大小边界 ---- */
	if (g_stage == 'b' || g_stage == 'a')
	printf("\n=== B. 大小边界 ===\n");
	if (g_stage == 'b' || g_stage == 'a') {
		static char big[20000];
		struct copy_mem cm;
		long r16, r16p1;

		r = call(fd, OP_BIND, (uint64_t)g_pid);
		printf("bind ret=%ld\n", r);

		memset(&cm, 0, sizeof(cm));
		cm.pid = g_pid; cm.addr = g_page; cm.buffer = (uint64_t)big; cm.size = 16384;
		r16 = call(fd, OP_READ, (uint64_t)&cm);
		cm.size = 16385;
		r16p1 = call(fd, OP_READ, (uint64_t)&cm);
		printf("read  16384 -> %ld (期望 0)\n", r16);
		printf("read  16385 -> %ld (期望 -7 E2BIG)\n", r16p1);

		cm.size = 16384;
		r16 = call(fd, OP_WRITE, (uint64_t)&cm);
		cm.size = 16385;
		r16p1 = call(fd, OP_WRITE, (uint64_t)&cm);
		printf("write 16384 -> %ld (期望 0)\n", r16);
		printf("write 16385 -> %ld (期望 -7, 与读一致)\n", r16p1);
	}

	/* ---- A. 多连接并发 + 增删 ---- */
	if (g_stage == 'a' || g_stage == 'm')
	printf("\n=== A. 活跃 I/O 期间连接增删 (报告的 -107 场景, 20 秒) ===\n");
	if (g_stage == 'a' || g_stage == 'm') {
		int fds[4], i;
		pthread_t io[4], churn;

		g_pid = (int)getpid();   /* bind 自己 */
		for (i = 0; i < 4; i++) {
			fds[i] = open_unit(&unit);
			if (fds[i] < 0) {
				fprintf(stderr, "第 %d 条连接开不出来\n", i);
				return 1;
			}
			r = call(fds[i], OP_BIND, (uint64_t)g_pid);
			if (r != 0)
				printf("  连接%d bind ret=%ld\n", i, r);
		}
		g_stop = 0;
		for (i = 0; i < 4; i++)
			pthread_create(&io[i], NULL, io_worker, &fds[i]);
		pthread_create(&churn, NULL, churn_worker, NULL);

		sleep(20);
		g_stop = 1;
		for (i = 0; i < 4; i++)
			pthread_join(io[i], NULL);
		pthread_join(churn, NULL);

		printf("I/O 成功 %ld  失败(非107) %ld  **-107 %ld**\n",
		       g_io_ok, g_io_fail, g_io_107);
		printf("连接增删: bind 成功 %ld / 失败 %ld\n", g_bind_ok, g_bind_fail);
		for (i = 0; i < 4; i++) {
			call(fds[i], OP_UNBIND, 0);
			close(fds[i]);
		}
	}

	/* ---- C. BIND/UNBIND 与在飞 I/O 并发 ---- */
	if (g_stage == 'c' || g_stage == 'm')
	printf("\n=== C. 反复 BIND/UNBIND 并发 (报告的 kpanic 场景, 15 秒) ===\n");
	if (g_stage == 'c' || g_stage == 'm') {
		g_stop = 0;
		g_io_ok = g_io_fail = g_io_107 = 0;
		g_bind_ok = g_bind_fail = 0;
		{
			int cfd = open_unit(&unit);
			pthread_t t;

			g_pid = (int)getpid();
			call(cfd, OP_BIND, (uint64_t)g_pid);
			pthread_create(&t, NULL, io_worker, &cfd);
			for (int k = 0; k < 300; k++) {
				call(cfd, OP_UNBIND, 0);
				usleep(300);
				call(cfd, OP_BIND, (uint64_t)g_pid);
				usleep(300);
			}
			g_stop = 1;
			pthread_join(t, NULL);
			close(cfd);
			printf("同连接反复 bind/unbind 300 轮, I/O 成功 %ld 失败 %ld -107 %ld\n",
			       g_io_ok, g_io_fail, g_io_107);
		}
	}

	close(fd);
	printf("\n全部完成, 设备未崩溃\n");
	return 0;
}
