/* net.h — 极简 HTTP 客户端 + JSON 取值 */
#ifndef _BNKRN_NET_H_
#define _BNKRN_NET_H_

#include <stddef.h>

/* 返回 0 成功; -1 网络错误; -2 HTTP 非 200 (resp 里是响应体) */
int bnkrn_http_post(const char *host, int port, const char *path,
		    const char *body, char **resp, size_t *resplen);

int bnkrn_json_str(const char *json, const char *key, char *out, size_t cap);
long bnkrn_json_int(const char *json, const char *key, long def);

#endif /* _BNKRN_NET_H_ */
