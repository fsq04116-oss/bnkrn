/* x25519.h — Curve25519 标量乘 (RFC 7748) */
#ifndef _BNKRN_X25519_H_
#define _BNKRN_X25519_H_

#include <stdint.h>

/* q = n * p (32 字节小端) */
int bnkrn_x25519(uint8_t *q, const uint8_t *n, const uint8_t *p);

/* q = n * 9, 用于生成公钥 */
int bnkrn_x25519_base(uint8_t *q, const uint8_t *n);

#endif /* _BNKRN_X25519_H_ */
