/*
 * bnkrn_stress.c — 稳定性与延迟测试 (v4)
 *
 * 覆盖:
 *   1. 反复 bind/unbind           (模拟进退游戏)
 *   2. 连续单次读写               (延迟基准)
 *   3. 批量读逐项结果             (OP_READ_BATCH_EX)
 *   4. 地址失效 / 权限不足        (细分错误码核对)
 *   5. 重连续跑                   (桥重启后重新 bind)
 *
 * 输出一份可复现的结果表: 每项成功/失败次数、失败率、平均/最大延迟。
 *
 * 编译:
 *   aarch64-linux-android21-clang -O2 -o bnkrn_stress bnkrn_stress.c
 * 运行:
 *   su -c "./bnkrn_stress <pid> [轮数]"
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>

#include <string>
#include <vector>
#include "BNKRN-对接头文件.h"

static uint64_t now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
}

struct stat_item {
	const char *name;
	uint32_t ok, fail;
	uint64_t us_sum, us_max;
};

static void rec(struct stat_item *s, int good, uint64_t us)
{
	if (good)
		s->ok++;
	else
		s->fail++;
	s->us_sum += us;
	if (us > s->us_max)
		s->us_max = us;
}

static void report(struct stat_item *s, int n)
{
	int i;

	printf("\n%-28s %8s %8s %10s %10s %10s\n",
	       "用例", "成功", "失败", "失败率", "平均us", "最大us");
	for (i = 0; i < n; i++) {
		uint32_t t = s[i].ok + s[i].fail;
		double fail_rate = t ? (100.0 * s[i].fail / t) : 0.0;
		double avg = t ? ((double)s[i].us_sum / t) : 0.0;

		printf("%-28s %8u %8u %9.2f%% %10.0f %10llu\n",
		       s[i].name, s[i].ok, s[i].fail, fail_rate, avg,
		       (unsigned long long)s[i].us_max);
	}
}

int main(int argc, char **argv)
{
	c_bnkrn &h = c_bnkrn::instance();
	pid_t pid;
	int rounds = 200;
	int i, bound = 0;
	uintptr_t page = 0;
	struct stat_item st[6];
	BNKRN_QUERY_REQUEST q;

	if (argc < 2) {
		fprintf(stderr, "用法: %s <pid> [轮数]\n", argv[0]);
		return 2;
	}
	pid = (pid_t)atoi(argv[1]);
	if (argc > 2)
		rounds = atoi(argv[2]);

	memset(st, 0, sizeof(st));
	st[0].name = "bind/unbind";
	st[1].name = "read(4B)";
	st[2].name = "write(4B)";
	st[3].name = "batch_ex";
	st[4].name = "err:unmapped";
	st[5].name = "err:readonly";

	/* 探活: 发一条 OP_QUERY, 收不到回包说明通道没通 */
	{
		BNKRN_QUERY_REQUEST probe;

		memset(&probe, 0, sizeof(probe));
		probe.magic = BNKRN_QUERY_MAGIC;
		if (h.xfer(OP_QUERY, (uintptr_t)&probe) != 0) {
			fprintf(stderr, "netlink 通道不通 (驱动没装 / unit 不对)\n");
			return 1;
		}
	}

	/* ---- 0. 协议自描述 ---- */
	memset(&q, 0, sizeof(q));
	q.magic = BNKRN_QUERY_MAGIC;
	if (h.xfer(OP_QUERY, (uintptr_t)&q) == 0) {
		printf("驱动版本 %s  协议 v%u  op 0x%02x..0x%02x\n",
		       q.ver, q.proto_ver, q.op_first, q.op_last);
		printf("能力位图 0x%08x  单次上限 %u  批量上限 %u  序号规则 %u\n",
		       q.want_caps, q.max_xfer, q.max_batch, q.seq_rule);
		printf("调用方 tgid %u  flags 0x%x\n", q.pid_self, q.flags);
	} else {
		printf("(OP_QUERY 不可用, 老版本驱动)\n");
	}

	/* 拿一个可写页做基准: 用目标进程自己的一页堆 */
	{
		char map[256];
		FILE *f;

		snprintf(map, sizeof(map), "/proc/%d/maps", pid);
		f = fopen(map, "r");
		if (f) {
			char line[512];

			while (fgets(line, sizeof(line), f)) {
				unsigned long a, b;
				char perm[8];

				if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) == 3 &&
				    perm[0] == 'r' && perm[1] == 'w' && (b - a) >= 0x1000) {
					page = (uintptr_t)a;
					break;
				}
			}
			fclose(f);
		}
	}
	if (!page) {
		fprintf(stderr, "目标进程里找不到可写页\n");
		return 1;
	}
	printf("基准页 0x%lx\n", (unsigned long)page);

	/* ---- 1~5 轮跑 ---- */
	for (i = 0; i < rounds; i++) {
		uint64_t t0;
		int r;

		/* bind / unbind (模拟进退游戏) */
		t0 = now_us();
		r = h.initialize(pid) ? 0 : -1;
		if (r == 0) {
			bound = 1;
			rec(&st[0], 1, now_us() - t0);

			/* 单次读 */
			{
				uint32_t v = 0;
				uint64_t t = now_us();

				bool ok = h.read(page, &v, 4);

				rec(&st[1], ok, now_us() - t);
			}

			/* 单次写 (写回原值, 不改内容) */
			{
				uint32_t v = 0;
				uint64_t t = now_us();

				if (h.read(page, &v, 4)) {
					r = h.write(page, &v, 4);
					rec(&st[2], r, now_us() - t);
				}
			}

			/* 批量读: 好页 + 坏页混在一起, 验证逐项结果 */
			{
				BNKRN_BATCH_REQUEST_EX *req;
				size_t sz = sizeof(*req) + 4 * sizeof(BNKRN_BATCH_ITEM_EX);
				uint32_t a = 0, b = 0, c = 0, d = 0;
				uint64_t t = now_us();

				req = (BNKRN_BATCH_REQUEST_EX *)calloc(1, sz);
				req->count = 4;
				req->items[0].addr = page;
				req->items[0].req_len = 4;
				req->items[0].buf = (uint64_t)&a;
				req->items[1].addr = 0x10;      /* 未映射 */
				req->items[1].req_len = 4;
				req->items[1].buf = (uint64_t)&b;
				req->items[2].addr = page + 4;
				req->items[2].req_len = 4;
				req->items[2].buf = (uint64_t)&c;
				req->items[3].addr = page + 8;
				req->items[3].req_len = 4;
				req->items[3].buf = (uint64_t)&d;

				r = (int)h.xfer(OP_READ_BATCH_EX, (uintptr_t)req);
				/* 好页两项应成功, 坏地址那项应报 EFAULT 类 */
				rec(&st[3], r == 0 && req->ok_count == 3 &&
				    req->err_count == 1, now_us() - t);
				rec(&st[4],
				    req->items[1].err == BNKRN_E_UNMAPPED, 0);
				free(req);
			}

			/* 只读页写: 应 EACCES */
			{
				uint32_t v = 0x41414141;
				uintptr_t ro = 0;
				char map[256];
				FILE *f;

				snprintf(map, sizeof(map), "/proc/%d/maps", pid);
				f = fopen(map, "r");
				if (f) {
					char line[512];

					while (fgets(line, sizeof(line), f)) {
						unsigned long a, b;
						char perm[8];

						if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) == 3 &&
						    perm[0] == 'r' && perm[1] == '-' &&
						    perm[2] == '-' && (b - a) >= 0x1000) {
							ro = (uintptr_t)a;
							break;
						}
					}
					fclose(f);
				}
					if (ro) {
						uint64_t t = now_us();
						COPY_MEMORY cm;
						long lr;
						memset(&cm, 0, sizeof(cm));
						cm.addr = ro; cm.buffer = &v; cm.size = 4;
						lr = h.xfer(OP_WRITE_MEM, (uintptr_t)&cm);
						rec(&st[5], lr == BNKRN_E_READONLY, now_us() - t);
					}
			}

			h.unbind();
			bound = 0;
		} else {
			rec(&st[0], 0, now_us() - t0);
		}

		if ((i + 1) % 50 == 0)
			printf("... %d/%d 轮\n", i + 1, rounds);
	}

	report(st, 6);

	/* ---- 结论 ---- */
	{
		uint32_t tf = 0, tt = 0;
		int k;

		for (k = 0; k < 6; k++) {
			tf += st[k].fail;
			tt += st[k].ok + st[k].fail;
		}
		printf("\n总计 %u 次操作, 失败 %u 次, 失败率 %.2f%%\n",
		       tt, tf, tt ? 100.0 * tf / tt : 0.0);
	}


	return 0;
}
