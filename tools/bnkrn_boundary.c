/*
 * bnkrn_boundary.c — 大小边界精确测试
 *
 * 报告说 "16,384 通过 / 16,385 失败, 读返回 EFAULT 写返回 EINVAL"。
 * 这里用 fork 出来的子进程持有真正写满的 64KB 内存, 父进程通过驱动跨进程读写,
 * 排除"地址只 fault in 了第一页"这类干扰。
 *
 * 用法: su -c "./bnkrn_boundary"
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <linux/netlink.h>

#define OP_BASE   0x574E0000u
#define OP_BIND   (OP_BASE + 0x01)
#define OP_UNBIND (OP_BASE + 0x02)
#define OP_READ   (OP_BASE + 0x03)
#define OP_WRITE  (OP_BASE + 0x04)
#define NL_MAGIC4 0x574E4C34u

/* 与 comm.h 的 COPY_MEMORY 完全一致: pid + pad + addr + buffer + size = 32 */
struct copy_mem {
	int32_t  pid;
	uint32_t pad;
	uint64_t addr;
	uint64_t buffer;
	uint64_t size;
};

struct nl_msg {
	uint32_t magic, op;
	uint64_t arg;
	int64_t  result;
	uint32_t seq, flags;
};

static int open_unit(void)
{
	int u, fd;
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };

	for (u = 29; u <= 35; u++) {
		fd = socket(AF_NETLINK, SOCK_RAW, u);
		if (fd < 0)
			continue;
		if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
			struct timeval tv = { 5, 0 };

			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
			return fd;
		}
		close(fd);
	}
	return -1;
}

static long call(int fd, uint32_t op, void *arg)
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
	m->arg = (uint64_t)(uintptr_t)arg;
	m->seq = 1;
	if (sendto(fd, buf, nh->nlmsg_len, 0, (struct sockaddr *)&k, sizeof(k)) < 0)
		return -errno;
	n = recv(fd, buf, sizeof(buf), 0);
	if (n <= 0)
		return -errno;
	return (long)((struct nl_msg *)NLMSG_DATA((struct nlmsghdr *)buf))->result;
}

int main(void)
{
	int pfd[2];
	pid_t child;
	uintptr_t base;
	uint32_t v;
	int fd;
	long r;
	const size_t kMax = 20000;
	static char rb[65536];
	static char wb[65536];

	if (pipe(pfd) < 0) {
		perror("pipe");
		return 1;
	}
	child = fork();
	if (child < 0) {
		perror("fork");
		return 1;
	}
	if (child == 0) {
		/* 子进程: 映射 64KB 并整块写满, 地址回传, 原地等父进程读完 */
		char *p = mmap(NULL, 65536, PROT_READ | PROT_WRITE,
			       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (p == MAP_FAILED)
			_exit(2);
		memset(p, 0xA5, 65536);
		if (write(pfd[1], &p, sizeof(p)) != sizeof(p))
			_exit(3);
		sleep(60);
		_exit(0);
	}
	close(pfd[1]);
	if (read(pfd[0], &base, sizeof(base)) != sizeof(base)) {
		fprintf(stderr, "子进程没回传地址\n");
		return 1;
	}
	close(pfd[0]);
	/* 等子进程 mmap 生效 */
	usleep(200000);

	printf("目标进程 pid=%d  映射地址 0x%lx (64KB 全部写过)\n",
	       child, (unsigned long)base);

	fd = open_unit();
	if (fd < 0) {
		fprintf(stderr, "找不到 bnkrn 通道\n");
		return 1;
	}

	memset(wb, 0x5A, sizeof(wb));

	printf("\n%-10s %-10s %s\n", "size", "read", "write");
	{
		static const size_t cases[] = { 4096, 8192, 16384, 16385, 20000 };
		size_t ci;

		for (ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
			size_t sz = cases[ci];
			struct copy_mem cm;
			long rr, wr;

			r = call(fd, OP_BIND, (void *)(uintptr_t)child);
			if (r != 0) {
				printf("bind ret=%ld\n", r);
				break;
			}

			memset(&cm, 0, sizeof(cm));
			cm.pid = child;
			cm.addr = base;
			cm.buffer = (uint64_t)(uintptr_t)rb;
			cm.size = sz;
			rr = call(fd, OP_READ, &cm);

			cm.buffer = (uint64_t)(uintptr_t)wb;
			wr = call(fd, OP_WRITE, &cm);

			printf("%-10zu %-10ld %ld%s\n", sz, rr, wr,
			       (rr == 0 && wr == 0) ? "  OK" :
			       (rr == -7 && wr == -7) ? "  <- 统一 E2BIG" :
			       (rr == -14 && wr == -22) ? "  <- 旧行为(读-14/写-22)" : "  <- 注意");
			call(fd, OP_UNBIND, NULL);
		}
	}

	close(fd);
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	printf("\n完成, 设备未崩溃\n");
	return 0;
}
