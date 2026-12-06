/*
 * bnkrn_hide.c — 直接发 netlink 命令测试模块自隐藏
 *
 * 用法: su -c "./bnkrn_hide 0"   隐藏
 *       su -c "./bnkrn_hide 1"   恢复
 *       su -c "./bnkrn_hide 2"   查状态
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <linux/netlink.h>

#define NL_MAGIC   0x574E4C31u
#define NL_MAGIC4  0x574E4C34u
#define OP_BASE    0x574E0000u

struct nl_req {
	uint32_t magic;
	uint32_t op;
	uint64_t arg;
	int64_t  result;
	uint32_t seq;
	uint32_t flags;
};

static int try_unit(int unit)
{
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK };
	int fd = socket(AF_NETLINK, SOCK_RAW, unit);

	if (fd < 0)
		return -1;
	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	{
		struct timeval tv = { 3, 0 };

		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	}
	return fd;
}

static long do_op(int fd, uint32_t op, uint64_t arg)
{
	char buf[256];
	struct nlmsghdr *nh = (struct nlmsghdr *)buf;
	struct nl_req *rq;
	struct sockaddr_nl k = { .nl_family = AF_NETLINK };
	ssize_t n;

	memset(buf, 0, sizeof(buf));
	nh->nlmsg_len = NLMSG_LENGTH(sizeof(*rq));
	nh->nlmsg_type = 0;
	nh->nlmsg_flags = 0;
	nh->nlmsg_seq = 1;
	rq = (struct nl_req *)NLMSG_DATA(nh);
	rq->magic = NL_MAGIC4;
	rq->op = op;
	rq->arg = arg;
	rq->seq = 1;

	if (sendto(fd, buf, nh->nlmsg_len, 0, (struct sockaddr *)&k, sizeof(k)) < 0) {
		perror("sendto");
		return -1;
	}
	n = recv(fd, buf, sizeof(buf), 0);
	if (n <= 0) {
		perror("recv");
		return -1;
	}
	{
		struct nlmsghdr *rn = (struct nlmsghdr *)buf;
		struct nl_req *rr = (struct nl_req *)NLMSG_DATA(rn);

		if (rr->magic != NL_MAGIC4) {
			fprintf(stderr, "回复 magic 0x%x 不对\n", rr->magic);
			return -1;
		}
		printf("op=0x%x result=%lld seq=%u flags=0x%x\n",
		       rr->op, (long long)rr->result, rr->seq, rr->flags);
		return (long)rr->result;
	}
}

int main(int argc, char **argv)
{
	int fd = -1, unit, action = 0;

	if (argc > 1)
		action = atoi(argv[1]);

	for (unit = 29; unit <= 35; unit++) {
		fd = try_unit(unit);
		if (fd >= 0)
			break;
	}
	if (fd < 0) {
		fprintf(stderr, "找不到 bnkrn netlink 通道 (29..35)\n");
		return 1;
	}
	printf("通道 unit=%d\n", unit);

	if (action == 0) {
		printf("--- 隐藏 ---\n");
		do_op(fd, OP_BASE + 0x71, 0);
	} else if (action == 1) {
		printf("--- 恢复 ---\n");
		do_op(fd, OP_BASE + 0x72, 0);
	} else {
		printf("--- 查状态 ---\n");
	}
	{
		long st = do_op(fd, OP_BASE + 0x73, 0);

		printf("隐藏状态 = %ld  (0=未隐藏 1=摘链表 2=摘链表+sysfs)\n", st);
	}
	close(fd);
	return 0;
}
