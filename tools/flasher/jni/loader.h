#ifndef _LOADER_H_
#define _LOADER_H_

/* 从内嵌载荷里挑出与当前内核匹配的一条, 认证 + 解密。
 *
 * bnkrn_payload_extract: 解密后写到 dest（老接口, 明文会落盘）
 * bnkrn_payload_load   : 解密后直接 finit_module 进内核, 明文不落盘;
 *                       内核这条路走不通时写 dest 并返回 WPE_NEED_INSMOD,
 *                       由调用方自己 insmod。
 */
int bnkrn_payload_extract(const char *dest);
int bnkrn_payload_load(const char *dest, const char *params);

/* 从授权服务器取载荷 (X25519 封箱), host 不带 http:// */
int bnkrn_payload_server(const char *dest, const char *params,
			const char *host, int port);

/* 只返回会选中的条目, 不解密 */
struct bnkrn_payload;
const struct bnkrn_payload *bnkrn_payload_peek(void);

#define WPE_OK          0
#define WPE_NEED_INSMOD 1      /* 已写好 dest, 请调用方 insmod */
#define WPE_NO_PAYLOAD  (-1)   /* 编译进来的是空表 */
#define WPE_NO_MATCH    (-2)   /* 没有匹配当前内核的 payload */
#define WPE_BAD_B64     (-3)
#define WPE_IO          (-4)
#define WPE_BAD_SIZE    (-5)
#define WPE_BAD_TAG     (-6)   /* 认证失败: 包被改过, 或不是给这台设备的 */

/* 当前内核 release */
void bnkrn_release(char *out, size_t cap);

#endif /* _LOADER_H_ */
