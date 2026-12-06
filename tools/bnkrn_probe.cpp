/*
 * bnkrn_probe.c — 逐个 op 单独探测, 定位哪一步会把设备打崩
 *
 * 用法: su -c "./bnkrn_probe <pid> <step>"
 *   step=1  只 bind
 *   step=2  bind + read
 *   step=3  bind + write
 *   step=4  bind + read_batch_ex (全好地址)
 *   step=5  bind + read_batch_ex (含坏地址)
 *   step=6  bind + query
 *   step=7  bind + unbind 往返
 *
 * 每一步之间打印序号, 崩了就能从最后一行看出是哪一步。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#include "BNKRN-对接头文件.h"

static uintptr_t find_page(pid_t pid, int want_write)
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

		if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) != 3)
			continue;
		if (b - a < 0x1000)
			continue;
		if (want_write && perm[0] == 'r' && perm[1] == 'w') {
			got = (uintptr_t)a;
			break;
		}
		if (!want_write && perm[0] == 'r' && perm[1] == '-') {
			got = (uintptr_t)a;
			break;
		}
	}
	fclose(f);
	return got;
}

int main(int argc, char **argv)
{
	c_bnkrn &h = c_bnkrn::instance();
	pid_t pid;
	int step;
	uintptr_t page;
	BNKRN_QUERY_REQUEST q;

	if (argc < 3) {
		fprintf(stderr, "用法: %s <pid> <step 1-7>\n", argv[0]);
		return 2;
	}
	pid = (pid_t)atoi(argv[1]);
	step = atoi(argv[2]);

	printf("[0] 探活 ...\n"); fflush(stdout);
	memset(&q, 0, sizeof(q));
	q.magic = BNKRN_QUERY_MAGIC;
	if (h.xfer(OP_QUERY, (uintptr_t)&q) != 0) {
		printf("[x] 通道不通\n");
		return 1;
	}
	printf("[0] OK  ver=%s proto=%u caps=0x%08x max_xfer=%u max_batch=%u seq=%u\n",
	       q.ver, q.proto_ver, q.want_caps, q.max_xfer, q.max_batch, q.seq_rule);
	fflush(stdout);

	if (step == 6)
		return 0;

	printf("[1] bind %d ...\n", pid); fflush(stdout);
	if (!h.initialize(pid)) {
		printf("[x] bind 失败\n");
		return 1;
	}
	printf("[1] OK\n"); fflush(stdout);

	page = find_page(pid, 1);
	printf("[i] 可写页 0x%lx\n", (unsigned long)page); fflush(stdout);

	if (step == 1)
		goto done;

	if (step == 2) {
		static char big[65536];
		size_t sz = (argc > 3) ? (size_t)strtoul(argv[3], NULL, 0) : 4;

		printf("[2] read size=%zu ...\n", sz); fflush(stdout);
		if (!h.read(page, big, sz)) {
			printf("[x] read size=%zu 失败\n", sz);
			goto done;
		}
		printf("[2] OK size=%zu 首4字节=%02x%02x%02x%02x\n",
		       sz, (unsigned char)big[0], (unsigned char)big[1],
		       (unsigned char)big[2], (unsigned char)big[3]);
		fflush(stdout);
		goto done;
	}

	if (step == 3) {
		uint32_t v = 0;

		printf("[3] read+write ...\n"); fflush(stdout);
		if (!h.read(page, &v, 4)) {
			printf("[x] read 失败\n");
			goto done;
		}
		if (!h.write(page, &v, 4)) {
			printf("[x] write 失败\n");
			goto done;
		}
		printf("[3] OK\n"); fflush(stdout);
		goto done;
	}

	if (step == 4 || step == 5) {
		BNKRN_BATCH_REQUEST_EX *req;
		size_t sz = sizeof(*req) + 4 * sizeof(BNKRN_BATCH_ITEM_EX);
		uint32_t a = 0, b = 0, c = 0, d = 0;
		int r;

		printf("[%d] batch_ex (bad=%d) ...\n", step, step == 5); fflush(stdout);
		req = (BNKRN_BATCH_REQUEST_EX *)calloc(1, sz);
		if (!req)
			goto done;
		req->count = 4;
		req->items[0].addr = page;
		req->items[0].req_len = 4;
		req->items[0].buf = (uint64_t)&a;
		if (step == 5) {
			req->items[1].addr = 0x10;    /* 未映射 */
		} else {
			req->items[1].addr = page + 4;
		}
		req->items[1].req_len = 4;
		req->items[1].buf = (uint64_t)&b;
		req->items[2].addr = page + 8;
		req->items[2].req_len = 4;
		req->items[2].buf = (uint64_t)&c;
		req->items[3].addr = page + 12;
		req->items[3].req_len = 4;
		req->items[3].buf = (uint64_t)&d;

		r = (int)h.xfer(OP_READ_BATCH_EX, (uintptr_t)req);
		printf("[%d] ret=%d ok=%u err=%u total=%llu\n", step, r,
		       req->ok_count, req->err_count,
		       (unsigned long long)req->total_read);
		for (uint32_t i = 0; i < req->count; i++)
			printf("    item%u addr=0x%lx len=%u/%u err=%d\n", i,
			       (unsigned long)req->items[i].addr,
			       req->items[i].out_len, req->items[i].req_len,
			       req->items[i].err);
		free(req);
		fflush(stdout);
		goto done;
	}

	if (step == 7) {
		printf("[7] unbind ...\n"); fflush(stdout);
		h.unbind();
		printf("[7] OK\n"); fflush(stdout);
		goto done;
	}

done:
	printf("[done] step=%d 完成\n", step); fflush(stdout);
	return 0;
}
