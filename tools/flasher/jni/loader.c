/* 内嵌载荷解包: base64 -> 认证 -> ChaCha20 -> finit_module
 *
 * 加密只解决三件事: 别人拿不到 ko、改不了包、换个设备用不了。
 * 真正挡住逆向的不是这个 key, 而是 --bind 绑进去的设备指纹 ——
 * 光把 key 挖出来, 没有那台设备的 serial+fingerprint 也解不开。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <stdint.h>

#include "loader.h"
#include "payload.h"
#include "chacha20.h"
#include "kdf.h"
#include "fetch.h"
#include "sha256.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef __NR_memfd_create
#define __NR_memfd_create 279      /* arm64 / asm-generic */
#endif
#ifndef __NR_finit_module
#define __NR_finit_module 273
#endif

/* key 每 4 字节小端异或 0xA5C3E10F, 运行时还原 */
#define KEY_MASK 0xA5C3E10Fu

static const unsigned int k_obf[8] = {
	0x1cbad691u, 0xb0bfab70u, 0x714cc6ccu, 0x43c8406du,
	0x9f972c1eu, 0xb85191f7u, 0x7ce5af84u, 0xa66b8e3au
};

static void key_build(unsigned char key[32])
{
	int i;

	for (i = 0; i < 8; i++) {
		unsigned int w = k_obf[i] ^ KEY_MASK;

		key[i * 4]     = (unsigned char)(w);
		key[i * 4 + 1] = (unsigned char)(w >> 8);
		key[i * 4 + 2] = (unsigned char)(w >> 16);
		key[i * 4 + 3] = (unsigned char)(w >> 24);
	}
}

/* ---- base64 ---- */
static int b64_val(int c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

static unsigned char *b64_decode(const char *in, size_t inlen, size_t *outlen)
{
	unsigned char *out;
	size_t cap = inlen / 4 * 3 + 4;
	size_t o = 0;
	unsigned int acc = 0;
	int bits = 0;
	size_t i;

	out = malloc(cap);
	if (!out)
		return NULL;

	for (i = 0; i < inlen; i++) {
		int v = b64_val((unsigned char)in[i]);

		if (v < 0) {
			if (in[i] == '=')
				break;
			continue;   /* 换行之类直接跳过 */
		}
		acc = (acc << 6) | (unsigned int)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (o >= cap)
				break;
			out[o++] = (unsigned char)((acc >> bits) & 0xFF);
		}
	}
	*outlen = o;
	return out;
}

/* ---- 当前内核 release (含 -android 后缀) ---- */
static int current_release(char *buf, size_t cap)
{
	FILE *f;
	const char *force = getenv("BNKRN_KVER_FORCE");
	char line[512];
	char *p, *e;
	size_t n;

	/* 只给测试/CI 用: 沙箱里读不到 /proc/version 时手动指定 */
	if (force && force[0]) {
		n = strlen(force);
		if (n == 0 || n >= cap)
			return -1;
		memcpy(buf, force, n);
		buf[n] = 0;
		return 0;
	}

	f = fopen("/proc/version", "r");
	if (!f)
		return -1;
	if (!fgets(line, (int)sizeof(line), f)) {
		fclose(f);
		return -1;
	}
	fclose(f);

	/* "Linux version 6.6.118-android15-8-gxxx ..." */
	p = strstr(line, "version ");
	if (!p)
		return -1;
	p += 8;
	e = strchr(p, ' ');
	n = e ? (size_t)(e - p) : strlen(p);
	if (n == 0 || n >= cap)
		return -1;
	memcpy(buf, p, n);
	buf[n] = 0;
	return 0;
}

/* "6.6.118-android15-8" -> "6.6";  "5.10.198" -> "5.10"
 * 只比前两段: 6.6.x 的 ko 能在 6.6.y 上刷, 6.1 的不会串到 6.6 去。 */
static int major_minor(const char *in, char *out, size_t cap)
{
	size_t n = 0;
	int dot = 0;

	if (!in)
		return -1;
	while (in[n] && n + 1 < cap) {
		if (in[n] >= '0' && in[n] <= '9') {
			out[n] = in[n];
			n++;
			continue;
		}
		if (in[n] == '.' && dot == 0) {
			out[n] = '.';
			n++;
			dot = 1;
			continue;
		}
		break;
	}
	if (n == 0)
		return -1;
	out[n] = 0;
	return 0;
}

/* "6.6.118" -> 118; 解析不到返回 -1
 *
 * 注意: 第二个 '.' 处必须先 in++ 再读数字。旧实现直接在 '.' 上读,
 * while 循环第一次就失败, 于是所有 x.y.z 都返回 0 —— 同一版本线里有多条
 * 载荷时 (比如 6.1.155 与 6.1.182) 永远只会挑到表里靠前的那条。
 */
static long patch_level(const char *in)
{
	long v = 0;
	int seg = 0;

	if (!in)
		return -1;
	while (*in) {
		if (*in == '.') {
			if (++seg == 2) {
				in++;          /* 跳过第二个点, 否则下面读不到数字 */
				while (*in >= '0' && *in <= '9') {
					v = v * 10 + (*in - '0');
					in++;
				}
				return v;
			}
			v = 0;
			in++;
			continue;
		}
		if (*in < '0' || *in > '9')
			return -1;
		in++;
	}
	return -1;
}

/* 先找版本段全等, 再退回同版本线; 同线里取 patch 最大的那条 */
static const struct bnkrn_payload *pick_payload(const char *release)
{
	char want[8];
	const struct bnkrn_payload *exact = NULL;
	const struct bnkrn_payload *loose = NULL;
	long loose_patch = -1;
	int i;

	if (major_minor(release, want, sizeof(want)) != 0)
		return NULL;

	for (i = 0; i < bnkrn_payload_cnt; i++) {
		char have[8];
		const struct bnkrn_payload *p = &bnkrn_payloads[i];

		if (!p->kver)
			continue;
		if (!strcmp(p->kver, release)) {
			exact = p;
			continue;
		}
		if (major_minor(p->kver, have, sizeof(have)) != 0)
			continue;
		if (strcmp(have, want) != 0)
			continue;
		{
			long pl = patch_level(p->kver);

			if (pl > loose_patch) {
				loose_patch = pl;
				loose = p;
			}
		}
	}
	return exact ? exact : loose;
}

struct modinfo_loc {
	size_t sh;      /* 段头在文件里的偏移 */
	size_t off;     /* 段内容在文件里的偏移 */
	size_t size;
};

/* 定位 .modinfo: 段头位置 + 内容范围 */
static int find_modinfo(const unsigned char *buf, size_t len, struct modinfo_loc *loc)
{
	uint64_t shoff;
	uint16_t shentsize, shnum, shstrndx;
	size_t names;
	uint64_t i;

	if (len < 64 || buf[0] != 0x7f || buf[1] != 'E' ||
	    buf[2] != 'L' || buf[3] != 'F')
		return -1;
	if (buf[4] != 2 || buf[5] != 1)         /* ELFCLASS64, LSB */
		return -1;

	memcpy(&shoff, buf + 0x28, 8);
	memcpy(&shentsize, buf + 0x3A, 2);
	memcpy(&shnum, buf + 0x3C, 2);
	memcpy(&shstrndx, buf + 0x3E, 2);
	if (shentsize < 64 || shnum == 0 || shstrndx >= shnum)
		return -1;
	if (shoff + (uint64_t)shentsize * shnum > len)
		return -1;

	{
		size_t tab = (size_t)(shoff + (uint64_t)shentsize * shstrndx);

		memcpy(&names, buf + tab + 0x18, 8);
		if (names >= len)
			return -1;
	}

	for (i = 0; i < shnum; i++) {
		size_t sh = (size_t)(shoff + i * shentsize);
		uint32_t nameoff;
		uint64_t off, size;
		const char *nm;

		memcpy(&nameoff, buf + sh, 4);
		memcpy(&off, buf + sh + 0x18, 8);
		memcpy(&size, buf + sh + 0x20, 8);
		if (names + nameoff >= len)
			continue;
		nm = (const char *)(buf + names + nameoff);
		if (strcmp(nm, ".modinfo") != 0)
			continue;
		if (off > len || off + size > len)
			return -1;
		loc->sh = sh;
		loc->off = (size_t)off;
		loc->size = (size_t)size;
		return 0;
	}
	return -1;
}

/* 把 vermagic 的版本号换成当前内核的, 后面 " SMP preempt mod_unload ..."
 * 这些 flags 原样保留 —— 内核比的就是空格之后那一段, 丢了必炸。 */
static unsigned char *fix_vermagic(unsigned char *buf, size_t *lenp, const char *release)
{
	const char *tag = "vermagic=";
	size_t taglen = strlen(tag);
	size_t devlen = strlen(release);
	struct modinfo_loc ml;
	unsigned char *val;
	const unsigned char *suf;
	char sufbuf[128];
	size_t toklen = 0, suflen, newlen;
	size_t pos, end, bn = 0, newoff, cap;
	unsigned char *blob, *nb;
	uint64_t o64, s64;

	val = memmem(buf, *lenp, tag, taglen);
	if (!val)
		return buf;
	val += taglen;

	while (val + toklen < buf + *lenp && val[toklen] != ' ' && val[toklen] != 0)
		toklen++;
	if (val + toklen >= buf + *lenp)
		return buf;

	suflen = strnlen((const char *)(val + toklen),
			 (size_t)(buf + *lenp - (val + toklen)));
	if (suflen >= sizeof(sufbuf))
		return buf;
	/* flags 先抄到本地再动 buf: 覆盖版本号会把原位置冲掉 */
	memcpy(sufbuf, val + toklen, suflen);
	sufbuf[suflen] = 0;
	suf = (const unsigned char *)sufbuf;
	newlen = devlen + suflen;

	if (toklen == devlen && !memcmp(val, release, devlen))
		return buf;                     /* 版本号本来就对 */

	/* 版本号不变长: 原地重写 版本号 + flags */
	if (devlen <= toklen) {
		memcpy(val, release, devlen);
		memcpy(val + devlen, suf, suflen);
		val[newlen] = 0;
		return buf;
	}

	if (find_modinfo(buf, *lenp, &ml) != 0)
		return buf;                     /* 不是 ELF, 动不了 */

	/* .modinfo 里后面还有空档就直接写 */
	if ((size_t)(val - buf) + newlen + 1 <= ml.off + ml.size) {
		memcpy(val, release, devlen);
		memcpy(val + devlen, suf, suflen);
		val[newlen] = 0;
		return buf;
	}

	/* 写不下: 整段 .modinfo 搬到文件尾, 段头指过去 */
	cap = ml.size + devlen + suflen + 128;
	blob = malloc(cap);
	if (!blob)
		return buf;

	pos = ml.off;
	end = ml.off + ml.size;
	while (pos < end) {
		const unsigned char *e = buf + pos;
		size_t elen = strnlen((const char *)e, end - pos);

		if (elen == 0)
			break;                  /* 后面全是填充 */
		if (!strncmp((const char *)e, tag, taglen)) {
			bn += (size_t)snprintf((char *)blob + bn, cap - bn,
					       "%s%s%s", tag, release,
					       (const char *)suf) + 1;
		} else {
			memcpy(blob + bn, e, elen);
			bn += elen;
			blob[bn++] = 0;
		}
		pos += elen + 1;
	}
	while (bn & 7)
		blob[bn++] = 0;

	newoff = (*lenp + 7) & ~(size_t)7;
	nb = realloc(buf, newoff + bn);
	if (!nb) {
		free(blob);
		return buf;
	}
	memset(nb + *lenp, 0, newoff - *lenp);
	memcpy(nb + newoff, blob, bn);
	free(blob);

	o64 = newoff;
	s64 = bn;
	memcpy(nb + ml.sh + 0x18, &o64, 8);
	memcpy(nb + ml.sh + 0x20, &s64, 8);

	*lenp = newoff + bn;
	return nb;
}

/* ---------- 设备指纹 / 内存加载 ---------- */

/* getprop 一个键, 去掉行尾空白 */
static void prop_get(const char *name, char *out, size_t cap)
{
	char cmd[160];
	FILE *p;

	out[0] = 0;
	snprintf(cmd, sizeof(cmd), "getprop %s", name);
	p = popen(cmd, "r");
	if (!p)
		return;
	if (fgets(out, (int)cap, p)) {
		size_t n = strlen(out);

		while (n && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
			     out[n - 1] == ' ' || out[n - 1] == '\t'))
			out[--n] = 0;
	}
	pclose(p);
}

/* serial|build.fingerprint —— mkpayload.py --bind 用的就是这一串 */
static const char *device_fp(void)
{
	static char fp[320];
	static int cached;
	char serial[128], build[192];

	if (cached)
		return fp[0] ? fp : NULL;
	cached = 1;

	prop_get("ro.serialno", serial, sizeof(serial));
	prop_get("ro.build.fingerprint", build, sizeof(build));
	if (!serial[0] && !build[0])
		return NULL;
	snprintf(fp, sizeof(fp), "%s|%s", serial, build);
	return fp;
}

/* 明文不落盘: memfd_create + finit_module(2) */
static int insmod_memfd(const unsigned char *img, size_t len, const char *params)
{
	int fd, rc;

#ifdef __NR_memfd_create
	fd = (int)syscall(__NR_memfd_create, "bnkrn", MFD_CLOEXEC);
#else
	fd = -1;
#endif
	if (fd < 0)
		return -1;
	if (write(fd, img, len) != (ssize_t)len) {
		close(fd);
		return -1;
	}
	lseek(fd, 0, SEEK_SET);
	rc = (int)syscall(__NR_finit_module, fd, params ? params : "", 0);
	close(fd);
	return rc;
}

/* ELF 头检查 + vermagic 改写。解密出来的字节都要过这一关,
 * 不管它是内嵌载荷还是从服务器取的。 */
static int payload_finish(unsigned char **plainp, size_t *lenp, const char *release)
{
	unsigned char *plain = *plainp;
	size_t plainlen = *lenp;

	if (plainlen < 64 || memcmp(plain, "\177ELF", 4) != 0) {
		unsigned int a = plainlen > 0 ? plain[0] : 0;
		unsigned int b = plainlen > 1 ? plain[1] : 0;
		unsigned int c = plainlen > 2 ? plain[2] : 0;
		unsigned int d = plainlen > 3 ? plain[3] : 0;

		printf("\033[31m[+]\033[0m 解出来不是 ELF: 头 %02x %02x %02x %02x, %zu 字节\n",
		       a, b, c, d, plainlen);
		memset(plain, 0, plainlen);
		free(plain);
		*plainp = NULL;
		return WPE_BAD_SIZE;
	}
	{
		unsigned int mach = (unsigned int)plain[18] | ((unsigned int)plain[19] << 8);

		if (mach != 0xb7)
			printf("\033[33m[+]\033[0m e_machine=0x%x, 期望 0xb7 (AArch64)\n", mach);
	}

	plain = fix_vermagic(plain, &plainlen, release);
	if (!plain) {
		*plainp = NULL;
		return WPE_IO;
	}
	*plainp = plain;
	*lenp = plainlen;
	return WPE_OK;
}

/* 解密 + 头检查 + 修 vermagic, 明文通过 out 返回(调用方负责清零释放) */
static int payload_plain(const struct bnkrn_payload **hitp,
			 unsigned char **out, size_t *outlen)
{
	char release[128];
	const struct bnkrn_payload *hit;
	unsigned char key[32];
	unsigned char *plain;
	size_t plainlen;
	int i;
	int rc;

	if (bnkrn_payload_cnt <= 0)
		return WPE_NO_PAYLOAD;

	if (current_release(release, sizeof(release)) != 0)
		return WPE_NO_MATCH;

	hit = pick_payload(release);
	if (!hit) {
		char want[32];

		if (major_minor(release, want, sizeof(want)) != 0)
			snprintf(want, sizeof(want), "?");
		printf("\033[31m[+] 没有 %s 的载荷, 可用: ", want);
		for (i = 0; i < bnkrn_payload_cnt; i++)
			printf("%s ", bnkrn_payloads[i].kver);
		printf("\033[0m\n");
		return WPE_NO_MATCH;
	}

	plain = b64_decode(hit->b64, strlen(hit->b64), &plainlen);
	if (!plain)
		return WPE_BAD_B64;
	if (plainlen != hit->size) {
		printf("[+] 解出来 %zu 字节, 头部声明 %u\n", plainlen, hit->size);
		free(plain);
		return WPE_BAD_SIZE;
	}

	key_build(key);
	{
		int bound = hit->flags & 1;
		const char *fp = bound ? device_fp() : NULL;

		if (bound && (!fp || !*fp)) {
			printf("\033[31m[+]\033[0m 这条载荷绑定了设备, 但读不到 serial/fingerprint\n");
			memset(plain, 0, plainlen);
			free(plain);
			memset(key, 0, sizeof(key));
			return WPE_BAD_TAG;
		}
		if (bnkrn_open(plain, plainlen, hit->nonce, hit->tag, hit->salt,
			       bound, fp, key) != 0) {
			printf("\033[31m[+]\033[0m 载荷校验失败: 包被改过, 或者这个包不是给这台设备的\n");
			memset(plain, 0, plainlen);
			free(plain);
			memset(key, 0, sizeof(key));
			return WPE_BAD_TAG;
		}
		printf("\033[36m[+]\033[0m 载荷认证通过%s\n", bound ? " (设备绑定)" : "");
	}
	memset(key, 0, sizeof(key));

	rc = payload_finish(&plain, &plainlen, release);
	if (rc != WPE_OK)
		return rc;

	*hitp = hit;
	*out = plain;
	*outlen = plainlen;
	return WPE_OK;
}

/* 老接口: 解密后写到 dest */
int bnkrn_payload_extract(const char *dest)
{
	const struct bnkrn_payload *hit = NULL;
	unsigned char *plain = NULL;
	size_t plainlen = 0;
	int fd, rc;
	ssize_t w;

	rc = payload_plain(&hit, &plain, &plainlen);
	if (rc != WPE_OK)
		return rc;

	fd = open(dest, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	if (fd < 0) {
		printf("[+] 写 %s 失败: %s\n", dest, strerror(errno));
		memset(plain, 0, plainlen);
		free(plain);
		return WPE_IO;
	}
	w = write(fd, plain, plainlen);
	close(fd);
	memset(plain, 0, plainlen);
	free(plain);

	if (w != (ssize_t)plainlen) {
		printf("[+] 写入不完整: %zd / %zu\n", w, plainlen);
		return WPE_IO;
	}

	printf("\033[36m[+]\033[0m 载荷 \033[32m%s\033[0m → %s (%zu 字节)\n",
	       hit->kver, dest, plainlen);
	return WPE_OK;
}

/* 新接口: 优先 memfd + finit_module（明文不进磁盘）,
 * finit_module 不可用/被 SELinux 拦下时才退回 dest + insmod。 */
/* 把明文装进内核: 先 memfd+finit_module, 不行再落盘并让调用方 insmod */
static int install_plain(unsigned char *plain, size_t plainlen, const char *dest,
			 const char *params, const char *label)
{
	int rc, fd;
	ssize_t w;

	rc = insmod_memfd(plain, plainlen, params);
	if (rc == 0) {
		printf("\033[36m[+]\033[0m 载荷 \033[32m%s\033[0m → 内核 (finit_module, %zu 字节, 未落盘)\n",
		       label, plainlen);
		memset(plain, 0, plainlen);
		free(plain);
		return WPE_OK;
	}
	printf("\033[33m[+]\033[0m finit_module 不可用 (%s), 退回落盘 + insmod\n",
	       strerror(errno));

	fd = open(dest, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	if (fd < 0) {
		printf("[+] 写 %s 失败: %s\n", dest, strerror(errno));
		memset(plain, 0, plainlen);
		free(plain);
		return WPE_IO;
	}
	w = write(fd, plain, plainlen);
	close(fd);
	memset(plain, 0, plainlen);
	free(plain);
	if (w != (ssize_t)plainlen) {
		printf("[+] 写入不完整: %zd / %zu\n", w, plainlen);
		return WPE_IO;
	}

	printf("\033[36m[+]\033[0m 载荷 \033[32m%s\033[0m → %s (%zu 字节)\n",
	       label, dest, plainlen);
	return WPE_NEED_INSMOD;
}

int bnkrn_payload_load(const char *dest, const char *params)
{
	const struct bnkrn_payload *hit = NULL;
	unsigned char *plain = NULL;
	size_t plainlen = 0;
	int rc;

	rc = payload_plain(&hit, &plain, &plainlen);
	if (rc != WPE_OK)
		return rc;
	return install_plain(plain, plainlen, dest, params, hit->kver);
}

/* 从授权服务器取: 载荷不在本地, 由服务器 X25519 封箱给这台设备 */
int bnkrn_payload_server(const char *dest, const char *params,
			const char *host, int port)
{
	char release[128], got[64] = "";
	unsigned char *plain = NULL;
	size_t len = 0;
	int rc;

	if (current_release(release, sizeof(release)) != 0)
		return WPE_NO_MATCH;
	printf("\033[36m[+]\033[0m 向 %s:%d 申请载荷 ...\n", host, port);
	if (bnkrn_server_fetch(host, port, NULL, &plain, &len, got, sizeof(got)) != 0)
		return WPE_BAD_TAG;
	printf("\033[36m[+]\033[0m 服务器下发 \033[32m%s\033[0m, %zu 字节, 封箱解包成功\n",
	       got[0] ? got : "?", len);

	rc = payload_finish(&plain, &len, release);
	if (rc != WPE_OK)
		return rc;
	return install_plain(plain, len, dest, params, got[0] ? got : "server");
}

/* 只看会选哪一条, 不解密 —— 给 main.c 打 banner 用 */
const struct bnkrn_payload *bnkrn_payload_peek(void)
{
	char release[128];

	if (bnkrn_payload_cnt <= 0)
		return NULL;
	if (current_release(release, sizeof(release)) != 0)
		return NULL;
	return pick_payload(release);
}

/* 给 main.c 用: 当前内核版本号 */
void bnkrn_release(char *out, size_t cap)
{
	if (current_release(out, cap) != 0 && cap)
		out[0] = 0;
}