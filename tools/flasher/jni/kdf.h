/* kdf.h — BNKRN 载荷密钥派生 / AEAD (见 kdf.c 顶部注释) */
#ifndef _BNKRN_KDF_H_
#define _BNKRN_KDF_H_

#include <stddef.h>
#include <stdint.h>

#define BNKRN_TAG_LEN 16
#define BNKRN_SALT_LEN 8

void bnkrn_derive(const uint8_t master[32], const uint8_t salt[BNKRN_SALT_LEN],
		  const char *device_fp,
		  uint8_t k_enc[32], uint8_t k_mac[32]);

void bnkrn_tag(const uint8_t k_mac[32], const uint8_t nonce[12],
	       const uint8_t *ct, size_t len, uint8_t tag[BNKRN_TAG_LEN]);

/* 校验 tag 后原地解密; 返回 0 成功, -1 认证失败 */
int bnkrn_open(uint8_t *buf, size_t len,
	       const uint8_t nonce[12], const uint8_t tag[BNKRN_TAG_LEN],
	       const uint8_t salt[BNKRN_SALT_LEN], int bound, const char *device_fp,
	       const uint8_t master[32]);

#endif /* _BNKRN_KDF_H_ */
