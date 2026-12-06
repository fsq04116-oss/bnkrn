/*
 * x25519.c — Curve25519 标量乘 (RFC 7748), 与 tweetnacl 同一套 16x16 位 limbs 写法
 *
 * 用途: 设备生成一对密钥, 把公钥交给服务器; 服务器用临时密钥对 + 设备公钥做
 * sealed box 把载荷密钥包起来。这样即使传输是明文 HTTP, 中间人也拿不到 ko。
 */
#include <stdint.h>
#include <string.h>

#include "x25519.h"

typedef int64_t i64;
typedef i64 gf[16];

static const gf _121665 = { 0xDB41, 1 };
static const uint8_t _9[32] = { 9 };

static void car25519(gf o)
{
	int i;
	i64 c;

	for (i = 0; i < 16; ++i) {
		o[i] += (1LL << 16);
		c = o[i] >> 16;
		o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
		o[i] -= c << 16;
	}
}

static void sel25519(gf p, gf q, int b)
{
	i64 t, i, c = ~(b - 1);

	for (i = 0; i < 16; ++i) {
		t = c & (p[i] ^ q[i]);
		p[i] ^= t;
		q[i] ^= t;
	}
}

static void pack25519(uint8_t *o, const gf n)
{
	int i, j, b;
	gf m, t;

	for (i = 0; i < 16; ++i)
		t[i] = n[i];
	car25519(t);
	car25519(t);
	car25519(t);
	for (j = 0; j < 2; ++j) {
		m[0] = t[0] - 0xffed;
		for (i = 1; i < 15; ++i) {
			m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
			m[i - 1] &= 0xffff;
		}
		m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
		b = (int)((m[15] >> 16) & 1);
		m[14] &= 0xffff;
		sel25519(t, m, 1 - b);
	}
	for (i = 0; i < 16; ++i) {
		o[2 * i] = (uint8_t)(t[i] & 0xff);
		o[2 * i + 1] = (uint8_t)(t[i] >> 8);
	}
}

static void unpack25519(gf o, const uint8_t *n)
{
	int i;

	for (i = 0; i < 16; ++i)
		o[i] = n[2 * i] + ((i64)n[2 * i + 1] << 8);
	o[15] &= 0x7fff;
}

static void f_add(gf o, const gf a, const gf b)
{
	int i;

	for (i = 0; i < 16; ++i)
		o[i] = a[i] + b[i];
}

static void f_sub(gf o, const gf a, const gf b)
{
	int i;

	for (i = 0; i < 16; ++i)
		o[i] = a[i] - b[i];
}

static void f_mul(gf o, const gf a, const gf b)
{
	i64 t[31];
	int i, j;

	for (i = 0; i < 31; ++i)
		t[i] = 0;
	for (i = 0; i < 16; ++i)
		for (j = 0; j < 16; ++j)
			t[i + j] += a[i] * b[j];
	for (i = 0; i < 15; ++i)
		t[i] += 38 * t[i + 16];
	for (i = 0; i < 16; ++i)
		o[i] = t[i];
	car25519(o);
	car25519(o);
}

static void f_sqr(gf o, const gf a)
{
	f_mul(o, a, a);
}

static void inv25519(gf o, const gf in)
{
	gf c;
	int a;

	for (a = 0; a < 16; ++a)
		c[a] = in[a];
	for (a = 253; a >= 0; --a) {
		f_sqr(c, c);
		if (a != 2 && a != 4)
			f_mul(c, c, in);
	}
	for (a = 0; a < 16; ++a)
		o[a] = c[a];
}

int bnkrn_x25519(uint8_t *q, const uint8_t *n, const uint8_t *p)
{
	uint8_t z[32];
	i64 x[80], r;
	int i;
	gf a, b, c, d, e, f;

	for (i = 0; i < 31; ++i)
		z[i] = n[i];
	z[31] = (uint8_t)((n[31] & 127) | 64);
	z[0] &= 248;
	unpack25519(x, p);
	for (i = 0; i < 16; ++i) {
		b[i] = x[i];
		d[i] = a[i] = c[i] = 0;
	}
	a[0] = d[0] = 1;
	for (i = 254; i >= 0; --i) {
		r = (z[i >> 3] >> (i & 7)) & 1;
		sel25519(a, b, (int)r);
		sel25519(c, d, (int)r);
		f_add(e, a, c);
		f_sub(a, a, c);
		f_add(c, b, d);
		f_sub(b, b, d);
		f_sqr(d, e);
		f_sqr(f, a);
		f_mul(a, c, a);
		f_mul(c, b, e);
		f_add(e, a, c);
		f_sub(a, a, c);
		f_sqr(b, a);
		f_sub(c, d, f);
		f_mul(a, c, _121665);
		f_add(a, a, d);
		f_mul(c, c, a);
		f_mul(a, d, f);
		f_mul(d, b, x);
		f_sqr(b, e);
		sel25519(a, b, (int)r);
		sel25519(c, d, (int)r);
	}
	for (i = 0; i < 16; ++i) {
		x[i + 16] = a[i];
		x[i + 32] = c[i];
		x[i + 48] = b[i];
		x[i + 64] = d[i];
	}
	inv25519(x + 32, x + 32);
	f_mul(x + 16, x + 16, x + 32);
	pack25519(q, x + 16);
	return 0;
}

int bnkrn_x25519_base(uint8_t *q, const uint8_t *n)
{
	return bnkrn_x25519(q, n, _9);
}
