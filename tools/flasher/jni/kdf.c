/*
 * kdf.c — BNKRN 载荷的密钥派生与 AEAD
 *
 * 目标:
 *   1) 保密   —— ChaCha20 (RFC 7539) 流加密
 *   2) 完整性 —— HMAC-SHA256 加密后认证 (encrypt-then-MAC), 截断 128 位
 *   3) 设备绑定 —— 密钥掺入目标设备的 ro.serialno + ro.build.fingerprint
 *   4) 每次构建换 salt, 同一份 ko 打两次包密文也不同
 *
 * 派生:
 *   k_enc0 = HMAC(master, "enc|" || salt8)
 *   k_mac0 = HMAC(master, "mac|" || salt8)
 *   bound:  dev    = SHA256(device_fp)
 *           k_enc  = HMAC(k_enc0, dev)      k_mac = HMAC(k_mac0, dev)
 *   free :  k_enc  = k_enc0                 k_mac = k_mac0
 *   tag = HMAC(k_mac, nonce12 || ciphertext)[0:16]
 *
 * master 由 loader.c 里运行期拼出来(不落在 .rodata 的一个数组里)。
 */
#include <stdint.h>
#include <string.h>

#include "chacha20.h"
#include "kdf.h"
#include "sha256.h"

/* "enc|"/"mac|" 前缀 + 8 字节 salt */
static void subkey(const uint8_t master[32], const char *tag,
		   const uint8_t salt[8], uint8_t out[32])
{
	uint8_t info[4];
	size_t n = strlen(tag);

	if (n > sizeof(info))
		n = sizeof(info);
	memcpy(info, tag, n);

	hmac_sha256_2(master, 32, info, n, salt, 8, out);
}

void bnkrn_derive(const uint8_t master[32], const uint8_t salt[8],
		  const char *device_fp,
		  uint8_t k_enc[32], uint8_t k_mac[32])
{
	uint8_t dev[SHA256_LEN];

	subkey(master, "enc|", salt, k_enc);
	subkey(master, "mac|", salt, k_mac);

	if (!device_fp || !*device_fp)
		return;

	sha256(device_fp, strlen(device_fp), dev);
	hmac_sha256(k_enc, 32, dev, sizeof(dev), k_enc);
	hmac_sha256(k_mac, 32, dev, sizeof(dev), k_mac);
}

void bnkrn_tag(const uint8_t k_mac[32], const uint8_t nonce[12],
	       const uint8_t *ct, size_t len, uint8_t tag[BNKRN_TAG_LEN])
{
	uint8_t full[SHA256_LEN];

	hmac_sha256_2(k_mac, 32, nonce, 12, ct, len, full);
	memcpy(tag, full, BNKRN_TAG_LEN);
}

int bnkrn_open(uint8_t *buf, size_t len,
	       const uint8_t nonce[12], const uint8_t tag[BNKRN_TAG_LEN],
	       const uint8_t salt[8], int bound, const char *device_fp,
	       const uint8_t master[32])
{
	uint8_t k_enc[32], k_mac[32], want[BNKRN_TAG_LEN];

	bnkrn_derive(master, salt, bound ? device_fp : NULL, k_enc, k_mac);
	bnkrn_tag(k_mac, nonce, buf, len, want);
	if (!ct_equal(want, tag, BNKRN_TAG_LEN))
		return -1;                      /* 包被改过, 或者这不是给这台设备的 */

	chacha20_xor(buf, len, k_enc, nonce);
	memset(k_enc, 0, sizeof(k_enc));
	memset(k_mac, 0, sizeof(k_mac));
	memset(want, 0, sizeof(want));
	return 0;
}
