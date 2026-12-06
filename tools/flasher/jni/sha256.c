/*
 * sha256.c — SHA-256 (FIPS 180-4) + HMAC-SHA256 (RFC 2104), 流式接口
 *
 * 刷入器做 "加密后认证" 用: ChaCha20 负责保密, HMAC-SHA256 负责完整性/防改包。
 * 选 SHA-256 而不是 Poly1305, 是因为要和 tools/mkpayload.py 的 hashlib 逐字节对拍。
 */
#include <stdint.h>
#include <string.h>

#include "sha256.h"

static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
	0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
	0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
	0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
	0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
	0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
	0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
	0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
	0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(uint32_t st[8], const uint8_t *p)
{
	uint32_t w[64], a, b, c, d, e, f, g, h, t1, t2;
	int i;

	for (i = 0; i < 16; i++)
		w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
		       ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
	for (; i < 64; i++) {
		uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);

		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	a = st[0]; b = st[1]; c = st[2]; d = st[3];
	e = st[4]; f = st[5]; g = st[6]; h = st[7];
	for (i = 0; i < 64; i++) {
		uint32_t S1 = ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25);
		uint32_t ch = (e & f) ^ (~e & g);
		uint32_t S0 = ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22);
		uint32_t maj = (a & b) ^ (a & c) ^ (b & c);

		t1 = h + S1 + ch + K[i] + w[i];
		t2 = S0 + maj;
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	st[0] += a; st[1] += b; st[2] += c; st[3] += d;
	st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static const uint32_t IV[8] = {
	0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
	0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};

void sha256_init(sha256_ctx *c)
{
	memcpy(c->h, IV, sizeof(c->h));
	c->len = 0;
	c->buf_len = 0;
}

void sha256_update(sha256_ctx *c, const void *data, size_t len)
{
	const uint8_t *p = data;

	c->len += len;
	if (c->buf_len) {
		size_t need = 64 - c->buf_len;

		if (len < need) {
			memcpy(c->buf + c->buf_len, p, len);
			c->buf_len += len;
			return;
		}
		memcpy(c->buf + c->buf_len, p, need);
		sha256_block(c->h, c->buf);
		p += need;
		len -= need;
		c->buf_len = 0;
	}
	while (len >= 64) {
		sha256_block(c->h, p);
		p += 64;
		len -= 64;
	}
	if (len) {
		memcpy(c->buf, p, len);
		c->buf_len = len;
	}
}

void sha256_final(sha256_ctx *c, uint8_t out[SHA256_LEN])
{
	uint64_t bits = c->len * 8;
	uint8_t pad[72];
	size_t padlen = (c->buf_len < 56) ? (56 - c->buf_len) : (120 - c->buf_len);
	int i;

	memset(pad, 0, sizeof(pad));
	pad[0] = 0x80;
	for (i = 0; i < 8; i++)
		pad[padlen + i] = (uint8_t)(bits >> (56 - 8 * i));
	sha256_update(c, pad, padlen + 8);
	/* sha256_update 已把 len 加上 padding, 这里只取结果 */
	for (i = 0; i < 8; i++) {
		out[i * 4]     = (uint8_t)(c->h[i] >> 24);
		out[i * 4 + 1] = (uint8_t)(c->h[i] >> 16);
		out[i * 4 + 2] = (uint8_t)(c->h[i] >> 8);
		out[i * 4 + 3] = (uint8_t)c->h[i];
	}
}

void sha256(const void *data, size_t len, uint8_t out[SHA256_LEN])
{
	sha256_ctx c;

	sha256_init(&c);
	sha256_update(&c, data, len);
	sha256_final(&c, out);
}

void hmac_sha256(const void *key, size_t klen,
		 const void *msg, size_t mlen,
		 uint8_t out[SHA256_LEN])
{
	uint8_t k[64], ipad[64], opad[64], inner[SHA256_LEN];
	sha256_ctx c;
	size_t i;

	memset(k, 0, sizeof(k));
	if (klen > sizeof(k)) {
		sha256(key, klen, k);
	} else {
		memcpy(k, key, klen);
	}
	for (i = 0; i < sizeof(k); i++) {
		ipad[i] = (uint8_t)(k[i] ^ 0x36);
		opad[i] = (uint8_t)(k[i] ^ 0x5c);
	}

	sha256_init(&c);
	sha256_update(&c, ipad, sizeof(ipad));
	sha256_update(&c, msg, mlen);
	sha256_final(&c, inner);

	sha256_init(&c);
	sha256_update(&c, opad, sizeof(opad));
	sha256_update(&c, inner, sizeof(inner));
	sha256_final(&c, out);
}

void hmac_sha256_2(const void *key, size_t klen,
		   const void *a, size_t alen,
		   const void *b, size_t blen,
		   uint8_t out[SHA256_LEN])
{
	uint8_t k[64], ipad[64], opad[64], inner[SHA256_LEN];
	sha256_ctx c;
	size_t i;

	memset(k, 0, sizeof(k));
	if (klen > sizeof(k)) {
		sha256(key, klen, k);
	} else {
		memcpy(k, key, klen);
	}
	for (i = 0; i < sizeof(k); i++) {
		ipad[i] = (uint8_t)(k[i] ^ 0x36);
		opad[i] = (uint8_t)(k[i] ^ 0x5c);
	}

	sha256_init(&c);
	sha256_update(&c, ipad, sizeof(ipad));
	sha256_update(&c, a, alen);
	if (b)
		sha256_update(&c, b, blen);
	sha256_final(&c, inner);

	sha256_init(&c);
	sha256_update(&c, opad, sizeof(opad));
	sha256_update(&c, inner, sizeof(inner));
	sha256_final(&c, out);
}

int ct_equal(const void *a, const void *b, size_t len)
{
	const uint8_t *x = a, *y = b;
	uint8_t d = 0;
	size_t i;

	for (i = 0; i < len; i++)
		d |= (uint8_t)(x[i] ^ y[i]);
	return d == 0;
}
