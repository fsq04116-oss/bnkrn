/*
 * net.c — 极简 HTTP/1.1 客户端 (只要 POST, 只用 IPv4)
 *
 * 为什么不用 TLS: 载荷本身是 X25519 封箱给这台设备的, 报文里只有公钥和密文,
 * 中间人抓到也解不开。TLS 在这里只增加体积和依赖, 不增加实际保密性。
 * 后台管理页面走的是 nginx + Let's Encrypt, 那是另一条路。
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "net.h"

static int connect_to(const char *host, int port)
{
	struct addrinfo hints, *res = NULL, *p;
	char service[16];
	int fd = -1;

	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	snprintf(service, sizeof(service), "%d", port);

	if (getaddrinfo(host, service, &hints, &res) != 0)
		return -1;

	for (p = res; p; p = p->ai_next) {
		fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
		if (fd < 0)
			continue;
		{
			struct timeval tv = { 4, 0 };

			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
			setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		}
		if (connect(fd, p->ai_addr, p->ai_addrlen) == 0)
			break;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	return fd;
}

static int write_all(int fd, const char *buf, size_t len)
{
	size_t off = 0;

	while (off < len) {
		ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);

		if (n <= 0)
			return -1;
		off += (size_t)n;
	}
	return 0;
}

int bnkrn_http_post(const char *host, int port, const char *path,
		    const char *body, char **resp, size_t *resplen)
{
	char head[1024];
	char *buf = NULL, *hdr_end;
	size_t cap = 0, len = 0, bodylen = body ? strlen(body) : 0;
	int fd, n;

	if (resplen)
		*resplen = 0;
	fd = connect_to(host, port);
	if (fd < 0) {
		snprintf(head, sizeof(head), "connect %s:%d: %s", host, port, strerror(errno));
		return -1;
	}

	n = snprintf(head, sizeof(head),
		     "POST %s HTTP/1.1\r\n"
		     "Host: %s\r\n"
		     "User-Agent: bnkrn-loader/1\r\n"
		     "Content-Type: application/json\r\n"
		     "Accept: application/json\r\n"
		     "Connection: close\r\n"
		     "Content-Length: %zu\r\n\r\n",
		     path, host, bodylen);
	if (write_all(fd, head, (size_t)n) != 0 ||
	    (bodylen && write_all(fd, body, bodylen) != 0)) {
		close(fd);
		return -1;
	}

	for (;;) {
		if (len + 4096 + 1 > cap) {
			size_t ncap = cap ? cap * 2 : 65536;
			char *nb;

			while (ncap < len + 4096 + 1)
				ncap *= 2;
			nb = realloc(buf, ncap);
			if (!nb) {
				free(buf);
				close(fd);
				return -1;
			}
			buf = nb;
			cap = ncap;
		}
		n = (int)recv(fd, buf + len, cap - len - 1, 0);
		if (n <= 0)
			break;
		len += (size_t)n;
	}
	close(fd);
	if (!buf)
		return -1;
	buf[len] = 0;

	hdr_end = strstr(buf, "\r\n\r\n");
	if (!hdr_end) {
		free(buf);
		return -1;
	}
	if (!strstr(buf, " 200 ")) {
		/* 非 200: 把响应体交给调用方打印, 方便定位 */
		*resp = strdup(hdr_end + 4);
		if (resplen)
			*resplen = strlen(*resp);
		free(buf);
		return -2;
	}
	*resp = strdup(hdr_end + 4);
	if (resplen)
		*resplen = strlen(*resp);
	free(buf);
	return 0;
}

/* 取 JSON 字符串字段: "key":"value" -> out */
int bnkrn_json_str(const char *json, const char *key, char *out, size_t cap)
{
	char pat[96], *p, *q;
	size_t n;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr((char *)json, pat);
	if (!p)
		return -1;
	p += strlen(pat);
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != ':')
		return -1;
	p++;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '"')
		return -1;
	p++;
	q = strchr(p, '"');
	if (!q)
		return -1;
	n = (size_t)(q - p);
	if (n >= cap)
		n = cap - 1;
	memcpy(out, p, n);
	out[n] = 0;
	return 0;
}

long bnkrn_json_int(const char *json, const char *key, long def)
{
	char pat[96], *p;
	long v;

	snprintf(pat, sizeof(pat), "\"%s\"", key);
	p = strstr((char *)json, pat);
	if (!p)
		return def;
	p += strlen(pat);
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p++ != ':')
		return def;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p == '-' || (*p >= '0' && *p <= '9')) {
		v = strtol(p, NULL, 10);
		return v;
	}
	return def;
}
