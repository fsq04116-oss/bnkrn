/* sha256.h — SHA-256 / HMAC-SHA256 / 常数时间比较 */
#ifndef _SHA256_H_
#define _SHA256_H_

#include <stddef.h>
#include <stdint.h>

#define SHA256_LEN 32
#define HMAC_TAG_LEN 16

typedef struct {
	uint32_t h[8];
	uint64_t len;
	uint8_t  buf[64];
	size_t   buf_len;
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t len);
void sha256_final(sha256_ctx *c, uint8_t out[SHA256_LEN]);
void sha256(const void *data, size_t len, uint8_t out[SHA256_LEN]);

void hmac_sha256(const void *key, size_t klen,
		 const void *msg, size_t mlen,
		 uint8_t out[SHA256_LEN]);

/* 两段消息的 HMAC: HMAC(key, a || b), 免去拼接缓冲 */
void hmac_sha256_2(const void *key, size_t klen,
		   const void *a, size_t alen,
		   const void *b, size_t blen,
		   uint8_t out[SHA256_LEN]);

/* 常数时间比较, 相等返回 1 */
int ct_equal(const void *a, const void *b, size_t len);

#endif /* _SHA256_H_ */
