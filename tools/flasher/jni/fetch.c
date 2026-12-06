/*
 * fetch.c — 从授权服务器取载荷 (X25519 封箱 + 设备身份)
 *
 * 流程:
 *   1. 设备私钥: 首次运行生成 32 字节随机数, 落到 DEV_ID_PATH (0600)
 *   2. 公钥 = X25519(sk, 9), 连同指纹上报 /api/v1/register
 *   3. POST /api/v1/payload 拿到 {epk, nonce, tag, b64}
 *   4. shared = X25519(sk, epk)
 *      k_enc  = SHA256("bnkrn-seal-v1" || shared || epk || pk)
 *      k_mac  = SHA256("bnkrn-mac-v1"  || shared || epk || pk)
 *      校验 tag 后 ChaCha20 解密
 *
 * 服务器主密钥不出服务器; 传输用明文 HTTP 也不影响 ko 的保密性。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>

#include "fetch.h"
#include "x25519.h"
#include "sha256.h"
#include "chacha20.h"
#include "net.h"

#ifndef BNKRN_LOADER_VER
#define BNKRN_LOADER_VER "2.0.2"
#endif

#define SEAL_INFO "bnkrn-seal-v1"
#define MAC_INFO  "bnkrn-mac-v1"

static const char *id_path(void)
{
	static char p[256];

	if (p[0])
		return p;
	if (access("/data/local/tmp", W_OK) == 0)
		snprintf(p, sizeof(p), "/data/local/tmp/.bnkrn_id");
	else
		snprintf(p, sizeof(p), "./.bnkrn_id");
	return p;
}

/* 读设备私钥; 没有就生成一份 */
static int load_dev_key(uint8_t sk[32])
{
	const char *path = id_path();
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd >= 0) {
		n = read(fd, sk, 32);
		close(fd);
		if (n == 32)
			return 0;
	}
	fd = open("/dev/urandom", O_RDONLY);
	if (fd < 0)
		return -1;
	n = read(fd, sk, 32);
	close(fd);
	if (n != 32)
		return -1;
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return -1;
	if (write(fd, sk, 32) != 32) {
		close(fd);
		return -1;
	}
	close(fd);
	return 0;
}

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

		while (n && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' '))
			out[--n] = 0;
	}
	pclose(p);
}

/* 与 mkpayload.py --bind / 服务器侧一致: serial|build.fingerprint */
static void device_fp(char *out, size_t cap)
{
	char serial[128], build[192];
	const char *env = getenv("BNKRN_FP");

	/* 允许外部覆盖 (调试/外壳脚本传指纹) */
	if (env && *env) {
		snprintf(out, cap, "%s", env);
		return;
	}
	prop_get("ro.serialno", serial, sizeof(serial));
	prop_get("ro.build.fingerprint", build, sizeof(build));
	snprintf(out, cap, "%s|%s", serial, build);
}

/* /proc/version 第一段的版本号: 6.1.138-android14-... -> 6.1.138 */
static void kernel_release(char *out, size_t cap)
{
	FILE *f = fopen("/proc/version", "r");
	char buf[512];

	out[0] = 0;
	if (!f)
		return;
	if (fgets(buf, sizeof(buf), f)) {
		char *p = strstr(buf, "version ");

		if (p) {
			size_t i = 0;

			p += 8;
			while (*p && *p != ' ' && *p != '-' && i + 1 < cap)
				out[i++] = *p++;
			out[i] = 0;
		}
	}
	fclose(f);
}

static int b64_decode(const char *in, unsigned char **out, size_t *outlen)
{
	static const signed char T[256] = {
		[0 ... 255] = -1,
		['A'] = 0, ['B'] = 1, ['C'] = 2, ['D'] = 3, ['E'] = 4, ['F'] = 5,
		['G'] = 6, ['H'] = 7, ['I'] = 8, ['J'] = 9, ['K'] = 10, ['L'] = 11,
		['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15, ['Q'] = 16, ['R'] = 17,
		['S'] = 18, ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23,
		['Y'] = 24, ['Z'] = 25,
		['a'] = 26, ['b'] = 27, ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31,
		['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35, ['k'] = 36, ['l'] = 37,
		['m'] = 38, ['n'] = 39, ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43,
		['s'] = 44, ['t'] = 45, ['u'] = 46, ['v'] = 47, ['w'] = 48, ['x'] = 49,
		['y'] = 50, ['z'] = 51,
		['0'] = 52, ['1'] = 53, ['2'] = 54, ['3'] = 55, ['4'] = 56, ['5'] = 57,
		['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['+'] = 62, ['/'] = 63,
	};
	size_t n = strlen(in), o = 0;
	unsigned char *buf = malloc(n / 4 * 3 + 4);
	uint32_t acc = 0;
	int bits = 0;
	size_t i;

	if (!buf)
		return -1;
	for (i = 0; i < n; i++) {
		signed char v = T[(unsigned char)in[i]];

		if (v < 0)
			continue;
		acc = (acc << 6) | (uint32_t)v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			buf[o++] = (unsigned char)((acc >> bits) & 0xff);
		}
	}
	*out = buf;
	*outlen = o;
	return 0;
}

static int hexval(const char *hex, uint8_t *out, size_t n)
{
	size_t i;

	if (strlen(hex) < n * 2)
		return -1;
	for (i = 0; i < n; i++) {
		unsigned v;

		if (sscanf(hex + i * 2, "%2x", &v) != 1)
			return -1;
		out[i] = (uint8_t)v;
	}
	return 0;
}

int bnkrn_server_fetch(const char *host, int port, const char *kver_hint,
		       unsigned char **plain, size_t *plen,
		       char *kver_out, size_t kver_cap)
{
	uint8_t sk[32], pk[32];
	char fp[360], kver[64], pubhex[80], body[1024];
	char *resp = NULL;
	size_t resplen = 0;
	char epk_hex[80], nonce_hex[40], tag_hex[40], size_s[32];
	uint8_t epk[32], nonce[12], tag[16], shared[32], k_enc[32], k_mac[32], want[32];
	unsigned char *ct = NULL, *buf = NULL;
	size_t ctlen = 0, want_len = 0;
	sha256_ctx sc;
	long size_decl;
	int rc;

	if (load_dev_key(sk) != 0) {
		fprintf(stderr, "[x] 生成/读取设备密钥失败\n");
		return -1;
	}
	bnkrn_x25519_base(pk, sk);
	for (rc = 0; rc < 32; rc++)
		snprintf(pubhex + rc * 2, 3, "%02x", pk[rc]);

	device_fp(fp, sizeof(fp));
	if (kver_hint && *kver_hint)
		snprintf(kver, sizeof(kver), "%s", kver_hint);
	else
		kernel_release(kver, sizeof(kver));

	/* 1) 注册（顺带上报机型/系统，后台统计用） */
	{
		char brand[48], model[64], osv[24], sdk[16], abi[24];

		prop_get("ro.product.brand", brand, sizeof(brand));
		prop_get("ro.product.model", model, sizeof(model));
		prop_get("ro.build.version.release", osv, sizeof(osv));
		prop_get("ro.build.version.sdk", sdk, sizeof(sdk));
		prop_get("ro.product.cpu.abi", abi, sizeof(abi));
		snprintf(body, sizeof(body),
			 "{\"fp\":\"%.300s\",\"kver\":\"%.40s\",\"pub\":\"%s\","
			 "\"brand\":\"%s\",\"model\":\"%s\",\"os\":\"%s\",\"sdk\":\"%s\",\"abi\":\"%s\"}",
			 fp, kver, pubhex, brand, model, osv, sdk, abi);
	}
	rc = bnkrn_http_post(host, port, "/api/v1/register", body, &resp, &resplen);
	if (rc != 0) {
		fprintf(stderr, "[x] register 失败 rc=%d %s\n", rc, resp ? resp : "");
		free(resp);
		return -1;
	}
	{
		char latest[32] = "";

		if (bnkrn_json_str(resp, "latest", latest, sizeof(latest)) == 0 &&
		    latest[0] && strcmp(latest, BNKRN_LOADER_VER) != 0)
			fprintf(stderr, "[!] 有新版本 %s (当前 %s): http://%s/download\n",
				latest, BNKRN_LOADER_VER, host);
	}
	free(resp);
	resp = NULL;

	/* 2) 取载荷 */
	snprintf(body, sizeof(body), "{\"fp\":\"%.300s\",\"kver\":\"%.40s\"}", fp, kver);
	rc = bnkrn_http_post(host, port, "/api/v1/payload", body, &resp, &resplen);
	if (rc != 0) {
		fprintf(stderr, "[x] 取载荷失败 rc=%d %s\n", rc, resp ? resp : "");
		free(resp);
		return -1;
	}
	if (bnkrn_json_str(resp, "epk", epk_hex, sizeof(epk_hex)) != 0 ||
	    bnkrn_json_str(resp, "nonce", nonce_hex, sizeof(nonce_hex)) != 0 ||
	    bnkrn_json_str(resp, "tag", tag_hex, sizeof(tag_hex)) != 0) {
		fprintf(stderr, "[x] 服务器响应缺少字段\n");
		free(resp);
		return -1;
	}
	{
		char *b64 = malloc(resplen + 1);

		if (!b64 || bnkrn_json_str(resp, "b64", b64, resplen + 1) != 0) {
			fprintf(stderr, "[x] 响应里没有 b64\n");
			free(b64);
			free(resp);
			return -1;
		}
		b64_decode(b64, &ct, &ctlen);
		free(b64);
	}
	size_decl = bnkrn_json_int(resp, "size", (long)ctlen);
	if (kver_out)
		bnkrn_json_str(resp, "kver", kver_out, kver_cap);
	free(resp);

	if (hexval(epk_hex, epk, 32) || hexval(nonce_hex, nonce, 12) ||
	    hexval(tag_hex, tag, 16)) {
		fprintf(stderr, "[x] 字段格式不对\n");
		free(ct);
		return -1;
	}

	/* 3) 解封 */
	bnkrn_x25519(shared, sk, epk);
	sha256_init(&sc);
	sha256_update(&sc, SEAL_INFO, strlen(SEAL_INFO));
	sha256_update(&sc, shared, 32);
	sha256_update(&sc, epk, 32);
	sha256_update(&sc, pk, 32);
	sha256_final(&sc, k_enc);

	sha256_init(&sc);
	sha256_update(&sc, MAC_INFO, strlen(MAC_INFO));
	sha256_update(&sc, shared, 32);
	sha256_update(&sc, epk, 32);
	sha256_update(&sc, pk, 32);
	sha256_final(&sc, k_mac);

	{
		uint8_t *mac_in = malloc(32 + 12 + ctlen);

		if (!mac_in) {
			free(ct);
			return -1;
		}
		memcpy(mac_in, epk, 32);
		memcpy(mac_in + 32, nonce, 12);
		memcpy(mac_in + 44, ct, ctlen);
		hmac_sha256(k_mac, 32, mac_in, 44 + ctlen, want);
		free(mac_in);
	}
	if (!ct_equal(want, tag, 16)) {
		fprintf(stderr, "[x] 封箱认证失败 (设备密钥/服务器不匹配)\n");
		free(ct);
		return -1;
	}

	buf = ct;
	chacha20_xor(buf, ctlen, k_enc, nonce);
	memset(k_enc, 0, sizeof(k_enc));
	memset(k_mac, 0, sizeof(k_mac));
	memset(sk, 0, sizeof(sk));

	if (size_decl > 0 && (size_t)size_decl != ctlen)
		fprintf(stderr, "[!] 长度不符: 头部 %ld, 实际 %zu\n", size_decl, ctlen);

	*plain = buf;
	*plen = ctlen;
	(void)want_len;
	return 0;
}

/* 统计数据上报: 一次性小请求, 失败/超时一律忽略 —— 服务器不在关键路径上 */
int bnkrn_ping(const char *host, int port, const char *kver)
{
	uint8_t sk[32], pk[32];
	char fp[360], body[900], brand[48], model[64], osv[24], sdk[16], pubhex[80];
	char *resp = NULL;
	size_t resplen = 0;
	int i, rc;

	if (getenv("BNKRN_NO_PING"))
		return 0;
	if (load_dev_key(sk) != 0)
		return -1;
	bnkrn_x25519_base(pk, sk);
	for (i = 0; i < 32; i++)
		snprintf(pubhex + i * 2, 3, "%02x", pk[i]);

	device_fp(fp, sizeof(fp));
	prop_get("ro.product.brand", brand, sizeof(brand));
	prop_get("ro.product.model", model, sizeof(model));
	prop_get("ro.build.version.release", osv, sizeof(osv));
	prop_get("ro.build.version.sdk", sdk, sizeof(sdk));

	snprintf(body, sizeof(body),
		 "{\"fp\":\"%.300s\",\"kver\":\"%.40s\",\"pub\":\"%s\","
		 "\"brand\":\"%s\",\"model\":\"%s\",\"os\":\"%s\",\"sdk\":\"%s\"}",
		 fp, kver ? kver : "", pubhex, brand, model, osv, sdk);
	rc = bnkrn_http_post(host, port, "/api/v1/ping", body, &resp, &resplen);
	free(resp);
	return rc == 0 ? 0 : -1;
}