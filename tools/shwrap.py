#!/usr/bin/env python3
"""把 shell 脚本打包成 ELF 可执行文件（shc 的最小替身）

用法:
    python tools/shwrap.py install.sh -o out/BNKRN-install.c
    # 然后用 NDK 编:
    aarch64-linux-android21-clang -Os -s -o BNKRN-install out/BNKRN-install.c

原理: 脚本字节以数组形式编进 ELF（可再做一层异或），运行时写进 memfd，
      然后 execve("/system/bin/sh", ["sh", "/proc/self/fd/N", ...argv])。
      得到的产物就是普通 ELF —— 可以再丢给商业壳（Virbox 等）做二次保护。
"""
import argparse
import os
import sys

TEMPLATE = r'''/* 由 tools/shwrap.py 生成, 勿手改 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <stdint.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef __NR_memfd_create
#define __NR_memfd_create 279
#endif

static const unsigned char k_obf[] = { %(key)s };

static const unsigned char script[] = {
%(data)s
};
static const unsigned int script_len = %(len)d;

int main(int argc, char **argv)
{
	char path[64];
	int fd, i;

	fd = (int)syscall(__NR_memfd_create, "sh", 0);
	if (fd < 0) {
		perror("memfd_create");
		return 1;
	}
	{
		unsigned char *buf = malloc(script_len);
		if (!buf) return 1;
		for (i = 0; i < (int)script_len; i++)
			buf[i] = script[i] ^ k_obf[i %% (int)sizeof(k_obf)];
		if (write(fd, buf, script_len) != (ssize_t)script_len) {
			perror("write");
			return 1;
		}
		memset(buf, 0, script_len);
		free(buf);
	}
	snprintf(path, sizeof(path), "/proc/self/fd/%%d", fd);

	{
		char **av = calloc((size_t)argc + 3, sizeof(char *));
		if (!av) return 1;
		av[0] = "sh";
		av[1] = path;
		for (i = 1; i < argc; i++)
			av[i + 1] = argv[i];
		av[argc + 1] = NULL;
		execv("/system/bin/sh", av);
		execv("/bin/sh", av);
		execv("/vendor/bin/sh", av);
	}
	perror("execv sh");
	return 127;
}
'''


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("script")
    ap.add_argument("-o", "--out", required=True)
    ap.add_argument("--key", default="", help="异或密钥(hex)，留空自动生成")
    a = ap.parse_args()

    raw = open(a.script, "rb").read()
    key = bytes.fromhex(a.key) if a.key else os.urandom(16)
    if not key:
        key = b"\x00"
    enc = bytes(b ^ key[i % len(key)] for i, b in enumerate(raw))

    lines = []
    for i in range(0, len(enc), 16):
        lines.append("\t" + ",".join("0x%02x" % b for b in enc[i:i + 16]) + ",")
    src = TEMPLATE % dict(
        key=",".join("0x%02x" % b for b in key),
        data="\n".join(lines),
        len=len(raw),
    )
    with open(a.out, "w", encoding="utf-8") as f:
        f.write(src)
    print("[OK] %s: %d 字节脚本 -> %s (key %d 字节)" % (a.script, len(raw), a.out, len(key)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
