/*
 * bnkrn_smoke.c — 驱动最小可用性自检 (v2 协议, 不依赖 v3)
 *
 * 两段:
 *   A 自证段: 绑定自己 -> mmap 一页 -> 经驱动写 0xDEADBEEF -> 本地读回校验
 *             (绑定自己时驱动走 copy_to_user 快路径, 但 op/协议/会话全走一遍)
 *   B 跨进程段: 绑定目标 pid -> 取 libc.so 基址 -> 经驱动读 ELF 头
 *             期望 7f 45 4c 46; 顺带读一条非 0 数据证明翻译/映射都对
 *
 * 用法: bnkrn_smoke <target_pid>
 * 编译: aarch64-linux-android21-clang -O2 -o bnkrn_smoke bnkrn_smoke.c
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <linux/netlink.h>

#define BNKRN_OP_BASE  0x574E0000u
#define BNKRN_NL_MAGIC 0x574E4C31u
#define BNKRN_NL_UNIT  29

enum {
    OP_BIND        = BNKRN_OP_BASE + 0x01,
    OP_UNBIND      = BNKRN_OP_BASE + 0x02,
    OP_READ_MEM    = BNKRN_OP_BASE + 0x03,
    OP_WRITE_MEM   = BNKRN_OP_BASE + 0x04,
    OP_MODULE_BASE = BNKRN_OP_BASE + 0x08,
};

typedef struct { uint32_t magic, op; uint64_t arg; int64_t result; } BNKRN_NL_MSG;
typedef struct { int32_t pid; uintptr_t addr; void *buffer; size_t size; } COPY_MEMORY;
typedef struct { int32_t pid; char *name; uintptr_t base; } MODULE_BASE;

static int g_fd = -1;
static uint32_t g_seq;

static long xfer(unsigned int op, uintptr_t arg)
{
    unsigned char sbuf[NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)];
    unsigned char rbuf[NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)];
    struct nlmsghdr *nlh, *rnlh;
    struct sockaddr_nl sa;
    struct iovec iov;
    struct msghdr msg;
    BNKRN_NL_MSG *m;
    ssize_t n;

    memset(sbuf, 0, sizeof(sbuf));
    nlh = (struct nlmsghdr *)sbuf;
    nlh->nlmsg_len = NLMSG_LENGTH(sizeof(BNKRN_NL_MSG));
    nlh->nlmsg_seq = ++g_seq;
    m = (BNKRN_NL_MSG *)NLMSG_DATA(nlh);
    m->magic = BNKRN_NL_MAGIC;
    m->op = op;
    m->arg = (uint64_t)arg;

    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    iov.iov_base = sbuf;
    iov.iov_len = nlh->nlmsg_len;
    memset(&msg, 0, sizeof(msg));
    msg.msg_name = &sa;
    msg.msg_namelen = sizeof(sa);
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;

    if (sendmsg(g_fd, &msg, 0) < 0)
        return -errno;
    n = recv(g_fd, rbuf, sizeof(rbuf), 0);
    if (n < (ssize_t)(NLMSG_HDRLEN + sizeof(BNKRN_NL_MSG)))
        return (n < 0) ? -errno : -ETIMEDOUT;
    rnlh = (struct nlmsghdr *)rbuf;
    m = (BNKRN_NL_MSG *)NLMSG_DATA(rnlh);
    if (m->magic != BNKRN_NL_MAGIC)
        return -EBADMSG;
    return (long)m->result;
}

static int bind_pid(int pid) { return (int)xfer(OP_BIND, (uintptr_t)pid); }

static int drv_read(int pid, uintptr_t addr, void *buf, size_t n)
{
    COPY_MEMORY cm = { pid, addr, buf, n };
    return (int)xfer(OP_READ_MEM, (uintptr_t)&cm);
}

static int drv_write(int pid, uintptr_t addr, const void *buf, size_t n)
{
    COPY_MEMORY cm = { pid, addr, (void *)buf, n };
    return (int)xfer(OP_WRITE_MEM, (uintptr_t)&cm);
}

int main(int argc, char **argv)
{
    struct sockaddr_nl sa;
    int pid = getpid();
    int target = argc > 1 ? atoi(argv[1]) : 0;
    int fail = 0;

    g_fd = socket(AF_NETLINK, SOCK_RAW, BNKRN_NL_UNIT);
    if (g_fd < 0) { perror("socket"); return 1; }
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    if (bind(g_fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { perror("bind"); return 1; }
    printf("[+] netlink unit=%d ok\n", BNKRN_NL_UNIT);

    /* ---- A: 自绑 + 写 + 读回 ---- */
    printf("\n== A 自证 (pid=%d) ==\n", pid);
    if (bind_pid(pid) != 0) { printf("[-] BIND self 失败\n"); return 1; }
    printf("[+] BIND self ok\n");

    void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) { perror("mmap"); return 1; }
    *(volatile uint32_t *)p = 0x11111111u;
    printf("[+] 页 %p 初值 0x%08x\n", p, *(uint32_t *)p);

    uint32_t want = 0xDEADBEEFu;
    int r = drv_write(pid, (uintptr_t)p, &want, sizeof(want));
    printf("[%c] 经驱动写 0xDEADBEEF -> ret=%d\n", r == 0 ? '+' : '-', r);
    if (r != 0) fail++;
    printf("     本地读回 0x%08x %s\n", *(uint32_t *)p,
           *(uint32_t *)p == want ? "(写入生效)" : "(未生效)");
    if (*(uint32_t *)p != want) fail++;

    uint32_t got = 0;
    r = drv_read(pid, (uintptr_t)p, &got, sizeof(got));
    printf("[%c] 经驱动读回 -> ret=%d val=0x%08x\n", r == 0 && got == want ? '+' : '-', r, got);
    if (r != 0 || got != want) fail++;

    if (!target) { printf("\n(没给目标 pid, 跳过 B 段)\n"); goto out; }

    /* ---- B: 跨进程读 ---- */
    printf("\n== B 跨进程 (pid=%d) ==\n", target);
    if (bind_pid(target) != 0) { printf("[-] BIND %d 失败 (进程不存在?)\n", target); fail++; goto out; }
    printf("[+] BIND %d ok\n", target);

    MODULE_BASE mb;
    char name[64] = "libc.so";
    memset(&mb, 0, sizeof(mb));
    mb.pid = target;
    mb.name = name;
    r = (int)xfer(OP_MODULE_BASE, (uintptr_t)&mb);
    printf("[%c] MODULE_BASE libc.so -> ret=%d base=0x%llx\n",
           r == 0 && mb.base ? '+' : '-', r, (unsigned long long)mb.base);
    if (r != 0 || !mb.base) { fail++; goto out; }

    unsigned char hdr[8] = {0};
    r = drv_read(target, mb.base, hdr, sizeof(hdr));
    printf("[%c] READ 8 字节 -> ret=%d  %02x %02x %02x %02x %02x %02x %02x %02x\n",
           r == 0 ? '+' : '-', r, hdr[0], hdr[1], hdr[2], hdr[3],
           hdr[4], hdr[5], hdr[6], hdr[7]);
    if (r != 0 || memcmp(hdr, "\x7f""ELF", 4) != 0) {
        printf("[-] 不是 ELF 头, 读路径有问题\n");
        fail++;
    } else {
        printf("[+] ELF 头正确 (7f 45 4c 46)\n");
    }

out:
    xfer(OP_UNBIND, 0);
    printf("\n%s\n", fail ? "=== 有用例失败 ===" : "=== 全部通过 ===");
    return fail ? 1 : 0;
}
