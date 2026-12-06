/* fetch.h — 从授权服务器取载荷 */
#ifndef _BNKRN_FETCH_H_
#define _BNKRN_FETCH_H_

#include <stddef.h>

/* 成功返回 0, *plain 由调用方 free 并清零 */
int bnkrn_server_fetch(const char *host, int port, const char *kver_hint,
		       unsigned char **plain, size_t *plen,
		       char *kver_out, size_t kver_cap);

/* 统计数据上报 (失败忽略) */
int bnkrn_ping(const char *host, int port, const char *kver);

#endif /* _BNKRN_FETCH_H_ */
