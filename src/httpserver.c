/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : httpserver.c
 * @brief : 极简 HTTP/1.1 接入服务器实现：零 cogo 依赖、零线程，仅 libc + 平台 socket。
 *          全文件阻塞写法；在 cogo 协程 + netio hook 下阻塞 socket 自动挂起 = 异步，本文件不感知。
 * @author : codeofcc
 * @email :
 * @version : 1.1.0
 * @date : 2026/12/21
 * @note 修改记录:
 * - 初始化版本 2026.12.21（从 mediaserver/c server_http.c 抽出的通用接入层）
 * - 2026.12.21 增加 hs_set_spawn 连接任务调度（每连接独立状态 + 活跃连接上限/退出等待）
 **********************************************************************************************************************/
#if defined(_MSC_VER)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#endif

#if !defined(_WIN32) && !defined(_WIN64) && !defined(__linux__) && !defined(__APPLE__)
#error "httpserver: unsupported platform"
#endif

#include "httpserver.h"
#include "array.h"
#include "map.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#define _HS_SOCK(fd) ((SOCKET)(fd))
#define _HS_CLOSE(fd) closesocket(_HS_SOCK(fd))
#define _HS_SEND_FLAGS 0
typedef int _hs_socklen_t;
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#define _HS_SOCK(fd) ((int)(fd))
#define _HS_CLOSE(fd) close(_HS_SOCK(fd))
#define _HS_SEND_FLAGS MSG_NOSIGNAL
typedef socklen_t _hs_socklen_t;
#endif

#define _HS_HEAD_MAX 4096
#define _HS_BODY_MAX 4096
#define _HS_RAW_CAP (_HS_HEAD_MAX + _HS_BODY_MAX + 1)
#define _HS_PARSE_CAP (_HS_HEAD_MAX + 1)
#define _HS_PENDING_CAP (_HS_HEAD_MAX + 1)
#define _HS_MAX_HANDLERS 64
#define _HS_MAX_MIDWARES 16
#define _HS_MAX_CONNS 64
#define _HS_COMMON_METHOD_COUNT 9
#define _HS_ACCEPT_TIMEOUT_MS 100
#define _HS_RESP_NONE 0
#define _HS_RESP_HEAD 1
#define _HS_RESP_FULL 2

typedef struct _hs_handler
{
	hs_handler_fn fn;
	void *user;
} _hs_handler_t;

/* 一个方法一个 map：key=注册 path 原文（末尾 '*' 为前缀键），value=handler */
typedef map(const char *, _hs_handler_t) _hs_route_map_t;

/* 常用 9 个方法固定数组槽；高频 GET/POST 放前面，静态表 strcmp 匹配 */
static const char *_hs_common_methods[_HS_COMMON_METHOD_COUNT] = {
	"GET", "POST", "HEAD", "PUT", "DELETE", "PATCH", "OPTIONS", "TRACE", "CONNECT"
};

typedef struct _hs_midware
{
	hs_midware_fn fn;
	void *user;
} _hs_midware_t;

struct hs_conn
{
	intptr_t fd;
	int taken_over;
	int resp_mode;
	int head_sent;
	size_t pending_len;
	char raw[_HS_RAW_CAP];
	char parse[_HS_PARSE_CAP];
	char pending[_HS_PENDING_CAP];
};

struct hs_server
{
	intptr_t listen_fd;
	int port;
	_hs_route_map_t *methods[_HS_COMMON_METHOD_COUNT]; /* 常用 9 个方法固定数组槽 */
	map(const char *, _hs_route_map_t *) *ext_methods;  /* 扩展方法名 → 内层 path→handler map */
	_hs_route_map_t *any_routes;                        /* NULL/"*" 任意方法 */
	int route_count;
	_hs_midware_t *midwares; /* cbase array，上限 _HS_MAX_MIDWARES */
	hs_spawn_fn spawn;       /* NULL=默认单连接串行；非 NULL=每连接任务 */
	void *spawn_user;
	volatile long active_conns; /* 活跃连接任务数（跨线程原子访问） */
	volatile long route_lock;   /* spawn 模式下串行化 cbase map 的共享工作槽 */
};

typedef struct _hs_conn_task
{
	hs_server_t *hs;
	intptr_t fd;
	hs_conn_t conn;
} _hs_conn_task_t;

/* ---- 平台错误码 / 等待 ---- */
static long _hs_atomic_inc(volatile long *p)
{
#if defined(_WIN32) || defined(_WIN64)
	return (long)InterlockedIncrement((volatile LONG *)p);
#else
	return __atomic_add_fetch(p, 1L, __ATOMIC_ACQ_REL);
#endif
}

static long _hs_atomic_dec(volatile long *p)
{
#if defined(_WIN32) || defined(_WIN64)
	return (long)InterlockedDecrement((volatile LONG *)p);
#else
	return __atomic_sub_fetch(p, 1L, __ATOMIC_ACQ_REL);
#endif
}

static long _hs_atomic_load(const volatile long *p)
{
#if defined(_WIN32) || defined(_WIN64)
	return (long)InterlockedCompareExchange((volatile LONG *)p, 0, 0);
#else
	return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#endif
}

/* cbase map 查询会写共享工作槽（entries[capacity]），spawn 模式下多任务查询需串行 */
static void _hs_lock_acquire(volatile long *p)
{
#if defined(_WIN32) || defined(_WIN64)
	while (InterlockedCompareExchange((volatile LONG *)p, 1, 0) != 0)
	{
	}
#else
	while (__atomic_exchange_n(p, 1L, __ATOMIC_ACQUIRE) != 0L)
	{
		while (__atomic_load_n(p, __ATOMIC_RELAXED) != 0L)
		{
		}
	}
#endif
}

static void _hs_lock_release(volatile long *p)
{
#if defined(_WIN32) || defined(_WIN64)
	InterlockedExchange((volatile LONG *)p, 0);
#else
	__atomic_store_n(p, 0L, __ATOMIC_RELEASE);
#endif
}

static int _hs_would_block(void)
{
#if defined(_WIN32) || defined(_WIN64)
	return WSAGetLastError() == WSAEWOULDBLOCK;
#else
	return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

static int _hs_interrupted(void)
{
#if defined(_WIN32) || defined(_WIN64)
	return WSAGetLastError() == WSAEINTR;
#else
	return errno == EINTR;
#endif
}

/* accept 的瞬时错误（EINTR/ECONNABORTED/EAGAIN 等）继续循环，不算致命错误 */
static int _hs_accept_transient(void)
{
#if defined(_WIN32) || defined(_WIN64)
	int e = WSAGetLastError();
	return e == WSAEINTR || e == WSAEWOULDBLOCK || e == WSAECONNABORTED;
#else
	return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNABORTED;
#endif
}

/* 返回 1=就绪，0=超时，-1=错误（保留平台错误码） */
static int _hs_wait_fd(intptr_t fd, int want_write, int timeout_ms)
{
#if defined(_WIN32) || defined(_WIN64)
	WSAPOLLFD p;
	p.fd = _HS_SOCK(fd);
	p.events = want_write ? POLLWRNORM : POLLRDNORM;
	p.revents = 0;
	{
		int r = WSAPoll(&p, 1, timeout_ms);
		if (r > 0)
		{
			if (p.revents & POLLNVAL)
			{
				WSASetLastError(WSAENOTSOCK);
				return -1;
			}
			return 1;
		}
		return r == 0 ? 0 : -1;
	}
#else
	struct pollfd p;
	p.fd = _HS_SOCK(fd);
	p.events = want_write ? POLLOUT : POLLIN;
	p.revents = 0;
	{
		int r = poll(&p, 1, timeout_ms);
		if (r > 0)
		{
			if (p.revents & POLLNVAL)
			{
				errno = EBADF;
				return -1;
			}
			return 1;
		}
		return r;
	}
#endif
}

static int _hs_set_nonblocking(intptr_t fd)
{
#if defined(_WIN32) || defined(_WIN64)
	u_long one = 1;
	return ioctlsocket(_HS_SOCK(fd), FIONBIO, &one) == 0 ? 0 : -1;
#else
	int flags = fcntl(_HS_SOCK(fd), F_GETFL, 0);
	if (flags < 0)
	{
		return -1;
	}
	return fcntl(_HS_SOCK(fd), F_SETFL, flags | O_NONBLOCK) < 0 ? -1 : 0;
#endif
}

#if defined(__APPLE__)
static void _hs_set_nosigpipe(intptr_t fd)
{
	int one = 1;
	(void)setsockopt(_HS_SOCK(fd), SOL_SOCKET, SO_NOSIGPIPE, &one, (socklen_t)sizeof(one));
}
#else
#define _hs_set_nosigpipe(fd) ((void)0)
#endif

/* ---- socket 小封装 ---- */
static long _hs_recv_some(intptr_t fd, void *buf, size_t len)
{
	for (;;)
	{
		long n;
#if defined(_WIN32) || defined(_WIN64)
		n = (long)recv(_HS_SOCK(fd), (char *)buf, (int)len, 0);
#else
		n = (long)recv(_HS_SOCK(fd), buf, len, 0);
#endif
		if (n >= 0)
		{
			return n;
		}
		if (_hs_interrupted())
		{
			continue;
		}
		if (_hs_would_block())
		{
			int w = _hs_wait_fd(fd, 0, -1);
			if (w > 0)
			{
				continue;
			}
			if (w < 0 && _hs_interrupted())
			{
				continue;
			}
			return -1;
		}
		return -1;
	}
}

static int _hs_send_all(intptr_t fd, const void *data, size_t len)
{
	const char *p = (const char *)data;
	size_t off = 0;
	while (off < len)
	{
		long n;
		size_t chunk = len - off;
#if defined(_WIN32) || defined(_WIN64)
		if (chunk > 0x7fffffffU)
		{
			chunk = 0x7fffffffU;
		}
		n = (long)send(_HS_SOCK(fd), p + off, (int)chunk, _HS_SEND_FLAGS);
#else
		n = (long)send(_HS_SOCK(fd), p + off, chunk, _HS_SEND_FLAGS);
#endif
		if (n > 0)
		{
			off += (size_t)n;
			continue;
		}
		if (n == 0)
		{
			return -1;
		}
		if (_hs_interrupted())
		{
			continue;
		}
		if (_hs_would_block())
		{
			int w = _hs_wait_fd(fd, 1, -1);
			if (w > 0)
			{
				continue;
			}
			if (w < 0 && _hs_interrupted())
			{
				continue;
			}
			return -1;
		}
		return -1;
	}
	return 0;
}

static intptr_t _hs_accept_one(intptr_t listen_fd)
{
	struct sockaddr_in addr;
	_hs_socklen_t addr_len = (_hs_socklen_t)sizeof(addr);
	memset(&addr, 0, sizeof(addr));
#if defined(_WIN32) || defined(_WIN64)
	{
		SOCKET s = accept(_HS_SOCK(listen_fd), (struct sockaddr *)&addr, &addr_len);
		if (s == INVALID_SOCKET)
		{
			return -1;
		}
		return (intptr_t)s;
	}
#else
	{
		int s = accept(_HS_SOCK(listen_fd), (struct sockaddr *)&addr, &addr_len);
		if (s < 0)
		{
			return -1;
		}
		return (intptr_t)s;
	}
#endif
}

/* ---- 通用小工具 ---- */
static const char *_hs_status_text(int status)
{
	switch (status)
	{
	case 101: return "Switching Protocols";
	case 200: return "OK";
	case 201: return "Created";
	case 202: return "Accepted";
	case 204: return "No Content";
	case 206: return "Partial Content";
	case 301: return "Moved Permanently";
	case 302: return "Found";
	case 304: return "Not Modified";
	case 400: return "Bad Request";
	case 401: return "Unauthorized";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 408: return "Request Timeout";
	case 409: return "Conflict";
	case 413: return "Payload Too Large";
	case 415: return "Unsupported Media Type";
	case 429: return "Too Many Requests";
	case 500: return "Internal Server Error";
	case 501: return "Not Implemented";
	case 502: return "Bad Gateway";
	case 503: return "Service Unavailable";
	case 504: return "Gateway Timeout";
	default: return "Unknown";
	}
}

static const char *_hs_memfind(const char *buf, size_t len, const char *needle, size_t needle_len)
{
	size_t i;
	if (len < needle_len)
	{
		return NULL;
	}
	for (i = 0; i + needle_len <= len; i++)
	{
		if (memcmp(buf + i, needle, needle_len) == 0)
		{
			return buf + i;
		}
	}
	return NULL;
}

static int _hs_ci_equal(const char *s, size_t n, const char *lit)
{
	size_t i;
	size_t lit_len = strlen(lit);
	if (n != lit_len)
	{
		return 0;
	}
	for (i = 0; i < n; i++)
	{
		if (tolower((unsigned char)s[i]) != tolower((unsigned char)lit[i]))
		{
			return 0;
		}
	}
	return 1;
}

static int _hs_range_has_ci(const char *hay, size_t hay_len, const char *needle)
{
	size_t need_len = strlen(needle);
	size_t i;
	size_t j;
	if (need_len == 0 || need_len > hay_len)
	{
		return 0;
	}
	for (i = 0; i + need_len <= hay_len; i++)
	{
		for (j = 0; j < need_len; j++)
		{
			if (tolower((unsigned char)hay[i + j]) != tolower((unsigned char)needle[j]))
			{
				break;
			}
		}
		if (j == need_len)
		{
			return 1;
		}
	}
	return 0;
}

/* ---- 请求解析 ---- */
/* head 是 c->parse 的副本（以 NUL 结尾），会原地把请求行切成 method/target/version；
 * 返回的指针都指向 head 内部。 */
static int _hs_parse_request(char *head, size_t head_len, const char **method, const char **path, const char **query, size_t *body_len)
{
	char *line_end;
	char *sp1;
	char *sp2;
	char *target;
	char *qm;
	char *cur;
	size_t seen_cl = 0;
	size_t cl = 0;

	if (head_len < 4)
	{
		return -1;
	}
	line_end = strstr(head, "\r\n");
	if (!line_end)
	{
		return -1;
	}
	/* 请求行：METHOD SP /target SP HTTP/1.1 */
	sp1 = (char *)memchr(head, ' ', (size_t)(line_end - head));
	if (!sp1 || sp1 == head)
	{
		return -1;
	}
	*sp1 = '\0';
	*method = head;
	target = sp1 + 1;
	sp2 = (char *)memchr(target, ' ', (size_t)(line_end - target));
	if (!sp2 || sp2 == target)
	{
		return -1;
	}
	*sp2 = '\0';
	if ((size_t)(line_end - (sp2 + 1)) != 8 || memcmp(sp2 + 1, "HTTP/1.1", 8) != 0)
	{
		return -1;
	}
	if (target[0] != '/')
	{
		return -1;
	}
	qm = strchr(target, '?');
	if (qm)
	{
		*qm = '\0';
		*path = target;
		*query = qm + 1;
	}
	else
	{
		*path = target;
		*query = target + strlen(target);
	}

	/* 头字段：逐行扫描，只识别 Content-Length，拒绝 Transfer-Encoding / Expect: 100-continue */
	cur = line_end + 2;
	for (;;)
	{
		char *next = strstr(cur, "\r\n");
		char *colon;
		size_t name_len;
		if (!next)
		{
			return -1;
		}
		if (next == cur)
		{
			if ((size_t)((next + 2) - head) != head_len)
			{
				return -1;
			}
			break;
		}
		colon = (char *)memchr(cur, ':', (size_t)(next - cur));
		if (!colon || colon == cur)
		{
			return -1;
		}
		name_len = (size_t)(colon - cur);
		if (_hs_ci_equal(cur, name_len, "Content-Length"))
		{
			char *vs = colon + 1;
			char *ve = next;
			char *p;
			size_t v = 0;
			int digits = 0;
			if (seen_cl)
			{
				return -1;
			}
			seen_cl = 1;
			while (vs < ve && (*vs == ' ' || *vs == '\t'))
			{
				vs++;
			}
			while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t'))
			{
				ve--;
			}
			if (vs == ve)
			{
				return -1;
			}
			for (p = vs; p < ve; p++)
			{
				if (*p < '0' || *p > '9')
				{
					return -1;
				}
				v = v * 10 + (size_t)(*p - '0');
				if (v > _HS_BODY_MAX)
				{
					return -1;
				}
				digits++;
			}
			if (digits == 0)
			{
				return -1;
			}
			cl = v;
		}
		else if (_hs_ci_equal(cur, name_len, "Transfer-Encoding"))
		{
			return -1;
		}
		else if (_hs_ci_equal(cur, name_len, "Expect"))
		{
			char *vs = colon + 1;
			char *ve = next;
			while (vs < ve && (*vs == ' ' || *vs == '\t'))
			{
				vs++;
			}
			while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t'))
			{
				ve--;
			}
			if (_hs_range_has_ci(vs, (size_t)(ve - vs), "100-continue"))
			{
				return -1;
			}
		}
		cur = next + 2;
	}
	*body_len = seen_cl ? cl : 0;
	return 0;
}

/* 读一个完整请求：先找 \r\n\r\n（头部上限 4096），再按 Content-Length 读 body（上限 4096）；
 * 头部读取阶段顺带多读到的 body 之后字节存 c->pending。失败返回 -1（调用方回 400）。 */
static int _hs_read_request(hs_conn_t *c, hs_request_t *req)
{
	size_t got = 0;
	size_t head_len = 0;
	size_t body_len = 0;
	size_t req_end;
	size_t body_have;
	size_t have;
	const char *method = NULL;
	const char *path = NULL;
	const char *query = NULL;

	for (;;)
	{
		const char *p = _hs_memfind(c->raw, got, "\r\n\r\n", 4);
		if (p)
		{
			head_len = (size_t)(p - c->raw) + 4;
			break;
		}
		if (got >= _HS_HEAD_MAX)
		{
			return -1;
		}
		{
			long n = _hs_recv_some(c->fd, c->raw + got, _HS_HEAD_MAX - got);
			if (n <= 0)
			{
				return -1;
			}
			got += (size_t)n;
		}
	}
	if (head_len > _HS_HEAD_MAX)
	{
		return -1;
	}
	memcpy(c->parse, c->raw, head_len);
	c->parse[head_len] = '\0';
	if (_hs_parse_request(c->parse, head_len, &method, &path, &query, &body_len) != 0)
	{
		return -1;
	}
	req_end = head_len + body_len;
	body_have = got - head_len;
	c->pending_len = 0;
	if (body_have > body_len)
	{
		size_t extra = body_have - body_len;
		memcpy(c->pending, c->raw + req_end, extra);
		c->pending_len = extra;
		have = body_len;
	}
	else
	{
		have = body_have;
	}
	while (have < body_len)
	{
		long n = _hs_recv_some(c->fd, c->raw + head_len + have, body_len - have);
		if (n <= 0)
		{
			return -1;
		}
		have += (size_t)n;
	}
	c->raw[req_end] = '\0';
	req->method = method;
	req->path = path;
	req->query = query;
	req->body = c->raw + head_len;
	req->body_len = body_len;
	req->raw = c->raw;
	req->head_len = head_len;
	return 0;
}

/* ---- 响应/接管 ---- */
static int _hs_begin_response(hs_conn_t *c, int mode, int status, const char *content_type, size_t content_length)
{
	const char *ct = content_type ? content_type : "application/octet-stream";
	char *hdr;
	size_t cap;
	int n;
	int rc;

	if (c->taken_over || c->resp_mode != _HS_RESP_NONE)
	{
		return -1;
	}
	c->resp_mode = mode;
	cap = strlen(ct) + 128;
	hdr = (char *)malloc(cap);
	if (!hdr)
	{
		return -1;
	}
	n = snprintf(hdr, cap, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", status, _hs_status_text(status), ct, content_length);
	if (n < 0 || (size_t)n >= cap)
	{
		free(hdr);
		return -1;
	}
	rc = _hs_send_all(c->fd, hdr, (size_t)n);
	free(hdr);
	if (rc != 0)
	{
		return -1;
	}
	c->head_sent = 1;
	return 0;
}

int hs_respond(hs_conn_t *c, int status, const char *content_type, const void *body, size_t len)
{
	if (_hs_begin_response(c, _HS_RESP_FULL, status, content_type, len) != 0)
	{
		return -1;
	}
	if (len == 0)
	{
		return 0;
	}
	return _hs_send_all(c->fd, body, len) == 0 ? 0 : -1;
}

int hs_respond_json(hs_conn_t *c, int status, const char *json)
{
	return hs_respond(c, status, "application/json", json, strlen(json));
}

int hs_send_head(hs_conn_t *c, int status, const char *content_type, size_t content_length)
{
	return _hs_begin_response(c, _HS_RESP_HEAD, status, content_type, content_length);
}

int hs_send(hs_conn_t *c, const void *data, size_t len)
{
	if (c->taken_over || c->resp_mode != _HS_RESP_HEAD || !c->head_sent)
	{
		return -1;
	}
	if (len == 0)
	{
		return 0;
	}
	return _hs_send_all(c->fd, data, len) == 0 ? 0 : -1;
}

intptr_t hs_takeover(hs_conn_t *c, const void **pending, size_t *pending_len)
{
	if (c->taken_over || c->resp_mode != _HS_RESP_NONE)
	{
		return -1;
	}
	c->taken_over = 1;
	if (pending != NULL && pending_len != NULL)
	{
		if (c->pending_len > 0)
		{
			*pending = c->pending;
			*pending_len = c->pending_len;
		}
		else
		{
			*pending = NULL;
			*pending_len = 0;
		}
	}
	return c->fd;
}

/* ---- 路由/服务器生命周期 ---- */
static int _hs_is_prefix_path(const char *path, size_t *prefix_len)
{
	size_t n = strlen(path);
	if (n > 0 && path[n - 1] == '*')
	{
		*prefix_len = n - 1;
		return 1;
	}
	return 0;
}

static int _hs_lookup_handler(_hs_route_map_t *routes, const char *path, _hs_handler_t *out)
{
	_hs_handler_t handler;
	_hs_handler_t best_handler;
	size_t best_len = 0;
	size_t i;
	int found = 0;

	/* 先精确查 path；同一个方法 map 里未命中再扫末尾 '*' 的前缀键，取最长前缀 */
	if (map_try_get(routes, path, &handler))
	{
		*out = handler;
		return 1;
	}
	for (i = 0; i < cap(routes); i++)
	{
		const char *key;
		size_t prefix_len;
		if (!map_is_entry(routes[i]))
		{
			continue;
		}
		key = routes[i].key;
		if (!_hs_is_prefix_path(key, &prefix_len))
		{
			continue;
		}
		if (strncmp(key, path, prefix_len) != 0)
		{
			continue;
		}
		if (!found || prefix_len > best_len)
		{
			best_handler = routes[i].value;
			best_len = prefix_len;
			found = 1;
		}
	}
	if (found)
	{
		*out = best_handler;
		return 1;
	}
	return 0;
}

static int _hs_common_method_index(const char *method)
{
	int i;
	for (i = 0; i < _HS_COMMON_METHOD_COUNT; i++)
	{
		if (strcmp(_hs_common_methods[i], method) == 0)
		{
			return i;
		}
	}
	return -1;
}

static int _hs_find_handler(hs_server_t *hs, const char *method, const char *path, _hs_handler_t *out)
{
	_hs_route_map_t *routes = NULL;
	int idx = _hs_common_method_index(method);
	int found = 0;
	int locked = hs->spawn != NULL;

	if (locked)
	{
		_hs_lock_acquire(&hs->route_lock);
	}
	/* 先查请求方法自己的 map：常用 9 个走固定数组，其它方法走扩展 map */
	if (idx >= 0)
	{
		if (_hs_lookup_handler(hs->methods[idx], path, out))
		{
			found = 1;
			goto done;
		}
	}
	else if (map_try_get(hs->ext_methods, method, &routes) && routes != NULL)
	{
		if (_hs_lookup_handler(routes, path, out))
		{
			found = 1;
			goto done;
		}
	}
	/* 未命中再查 NULL/"*" 任意方法 map */
	if (_hs_lookup_handler(hs->any_routes, path, out))
	{
		found = 1;
	}
done:
	if (locked)
	{
		_hs_lock_release(&hs->route_lock);
	}
	return found;
}

static void _hs_free_routes(hs_server_t *hs)
{
	int j;
	size_t i;
	for (j = 0; j < _HS_COMMON_METHOD_COUNT; j++)
	{
		if (hs->methods[j] != NULL)
		{
			map_unmake(hs->methods[j]);
			hs->methods[j] = NULL;
		}
	}
	if (hs->ext_methods != NULL)
	{
		for (i = 0; i < cap(hs->ext_methods); i++)
		{
			if (map_is_entry(hs->ext_methods[i]))
			{
				_hs_route_map_t *routes = hs->ext_methods[i].value;
				if (routes != NULL)
				{
					map_unmake(routes);
				}
			}
		}
		map_unmake(hs->ext_methods);
		hs->ext_methods = NULL;
	}
	if (hs->any_routes != NULL)
	{
		map_unmake(hs->any_routes);
		hs->any_routes = NULL;
	}
}

static int _hs_parse_ipv4(const char *s, struct in_addr *out)
{
	unsigned int parts[4];
	int part = 0;
	const char *p = s;
	if (!s || *s == '\0')
	{
		return -1;
	}
	for (;;)
	{
		unsigned int v = 0;
		int digits = 0;
		if (*p < '0' || *p > '9')
		{
			return -1;
		}
		while (*p >= '0' && *p <= '9')
		{
			v = v * 10 + (unsigned int)(*p - '0');
			if (v > 255 || digits >= 3)
			{
				return -1;
			}
			digits++;
			p++;
		}
		if (digits == 0 || part >= 4)
		{
			return -1;
		}
		parts[part++] = v;
		if (*p == '\0')
		{
			break;
		}
		if (*p != '.')
		{
			return -1;
		}
		p++;
		if (part >= 4)
		{
			return -1;
		}
	}
	if (part != 4)
	{
		return -1;
	}
	out->s_addr = htonl((parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3]);
	return 0;
}

hs_server_t *hs_create(const char *bind_ip, int port)
{
	hs_server_t *hs;
	intptr_t lfd = -1;
	struct sockaddr_in addr;
	struct in_addr bind_addr;
	int i;

	if (port < 0 || port > 65535)
	{
		return NULL;
	}
	if (bind_ip == NULL || bind_ip[0] == '\0' || strcmp(bind_ip, "0.0.0.0") == 0)
	{
		bind_addr.s_addr = htonl(INADDR_ANY);
	}
	else if (_hs_parse_ipv4(bind_ip, &bind_addr) != 0)
	{
		return NULL;
	}

#if defined(_WIN32) || defined(_WIN64)
	{
		WSADATA wsa;
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		{
			return NULL;
		}
	}
#endif

	hs = (hs_server_t *)calloc(1, sizeof(*hs));
	if (!hs)
	{
#if defined(_WIN32) || defined(_WIN64)
		WSACleanup();
#endif
		return NULL;
	}
	hs->listen_fd = -1;
	hs->port = 0;
	hs->midwares = array_make(_hs_midware_t, 0, 0);
	if (!hs->midwares)
	{
		goto fail;
	}
	for (i = 0; i < _HS_COMMON_METHOD_COUNT; i++)
	{
		hs->methods[i] = (_hs_route_map_t *)map_make(const char *, _hs_handler_t);
		if (!hs->methods[i])
		{
			goto fail;
		}
	}
	hs->ext_methods = map_make(const char *, _hs_route_map_t *);
	if (!hs->ext_methods)
	{
		goto fail;
	}
	hs->any_routes = (_hs_route_map_t *)map_make(const char *, _hs_handler_t);
	if (!hs->any_routes)
	{
		goto fail;
	}

#if defined(_WIN32) || defined(_WIN64)
	{
		SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
		if (s == INVALID_SOCKET)
		{
			goto fail;
		}
		lfd = (intptr_t)s;
	}
#else
	{
		int s = socket(AF_INET, SOCK_STREAM, 0);
		if (s < 0)
		{
			goto fail;
		}
		lfd = (intptr_t)s;
	}
	{
		int one = 1;
		(void)setsockopt(_HS_SOCK(lfd), SOL_SOCKET, SO_REUSEADDR, &one, (socklen_t)sizeof(one));
	}
#endif
	if (_hs_set_nonblocking(lfd) != 0)
	{
		goto fail;
	}
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((unsigned short)port);
	addr.sin_addr = bind_addr;
	if (bind(_HS_SOCK(lfd), (struct sockaddr *)&addr, (_hs_socklen_t)sizeof(addr)) != 0)
	{
		goto fail;
	}
	if (listen(_HS_SOCK(lfd), 64) != 0)
	{
		goto fail;
	}
	{
		struct sockaddr_in bound;
		_hs_socklen_t bound_len = (_hs_socklen_t)sizeof(bound);
		memset(&bound, 0, sizeof(bound));
		if (getsockname(_HS_SOCK(lfd), (struct sockaddr *)&bound, &bound_len) != 0)
		{
			goto fail;
		}
		hs->port = (int)ntohs(bound.sin_port);
	}
	hs->listen_fd = lfd;
	return hs;

fail:
	if (lfd >= 0)
	{
		_HS_CLOSE(lfd);
	}
	_hs_free_routes(hs);
	if (hs->midwares)
	{
		array_unmake(hs->midwares);
	}
	free(hs);
#if defined(_WIN32) || defined(_WIN64)
	WSACleanup();
#endif
	return NULL;
}

void hs_destroy(hs_server_t *hs)
{
	if (hs->listen_fd >= 0)
	{
		_HS_CLOSE(hs->listen_fd);
		hs->listen_fd = -1;
	}
	_hs_free_routes(hs);
	if (hs->midwares)
	{
		array_unmake(hs->midwares);
	}
	free(hs);
#if defined(_WIN32) || defined(_WIN64)
	WSACleanup();
#endif
}

int hs_port(const hs_server_t *hs)
{
	return hs->port;
}

int hs_add_handler(hs_server_t *hs, const char *method, const char *path, hs_handler_fn fn, void *user)
{
	_hs_handler_t handler;
	_hs_route_map_t *routes = NULL;
	int is_new = 0;
	int idx;

	if (hs->route_count >= _HS_MAX_HANDLERS)
	{
		return -1;
	}
	handler.fn = fn;
	handler.user = user;
	if (method == NULL || strcmp(method, "*") == 0)
	{
		if (map_add(hs->any_routes, path, handler) == 0)
		{
			return -1;
		}
		hs->route_count++;
		return 0;
	}
	idx = _hs_common_method_index(method);
	if (idx >= 0)
	{
		/* map_add 宏直接更新 methods[idx] 数组槽，无需手工写回 */
		if (map_add(hs->methods[idx], path, handler) == 0)
		{
			return -1;
		}
		hs->route_count++;
		return 0;
	}
	/* 扩展方法：method 名进外层 map（字符串 key 由 map 深拷贝），每个方法一个内层 path→handler map */
	if (!map_try_get(hs->ext_methods, method, &routes) || routes == NULL)
	{
		routes = (_hs_route_map_t *)map_make(const char *, _hs_handler_t);
		if (!routes)
		{
			return -1;
		}
		if (map_add(hs->ext_methods, method, routes) == 0)
		{
			map_unmake(routes);
			return -1;
		}
		is_new = 1;
	}
	if (map_add(routes, path, handler) == 0)
	{
		if (is_new)
		{
			(void)map_remove(hs->ext_methods, method);
			map_unmake(routes);
		}
		return -1;
	}
	/* 内层 map_add 可能 resize 改变 routes 指针，写回扩展外层条目 */
	if (map_add(hs->ext_methods, method, routes) == 0)
	{
		return -1;
	}
	hs->route_count++;
	return 0;
}

int hs_add_midware(hs_server_t *hs, hs_midware_fn fn, void *user)
{
	_hs_midware_t m;
	if (len(hs->midwares) >= _HS_MAX_MIDWARES)
	{
		return -1;
	}
	m.fn = fn;
	m.user = user;
	array_append(hs->midwares, m);
	return 0;
}

void hs_set_spawn(hs_server_t *hs, hs_spawn_fn spawn, void *user)
{
	hs->spawn = spawn;
	hs->spawn_user = user;
}

/* ---- 连接处理 ---- */
static void _hs_close_conn_if_needed(hs_conn_t *c)
{
	if (!c->taken_over)
	{
		_HS_CLOSE(c->fd);
	}
}

static void _hs_handle_conn(hs_server_t *hs, hs_conn_t *c, intptr_t fd)
{
	hs_request_t req;
	size_t i;

	memset(c, 0, sizeof(*c));
	c->fd = fd;
	_hs_set_nosigpipe(fd);
	if (_hs_read_request(c, &req) != 0)
	{
		(void)hs_respond(c, 400, "text/plain", "bad request\n", 12);
		_hs_close_conn_if_needed(c);
		return;
	}
	for (i = 0; i < len(hs->midwares); i++)
	{
		if (hs->midwares[i].fn(c, &req, hs->midwares[i].user) != 0)
		{
			_hs_close_conn_if_needed(c);
			return;
		}
	}
	{
		_hs_handler_t handler;
		if (_hs_find_handler(hs, req.method, req.path, &handler))
		{
			handler.fn(c, &req, handler.user);
			_hs_close_conn_if_needed(c);
			return;
		}
	}
	(void)hs_respond(c, 404, "text/plain", "not found\n", 10);
	_hs_close_conn_if_needed(c);
}

static void _hs_conn_task_main(void *arg)
{
	_hs_conn_task_t *task = (_hs_conn_task_t *)arg;
	hs_server_t *hs = task->hs;
	_hs_handle_conn(hs, &task->conn, task->fd);
	free(task);
	(void)_hs_atomic_dec(&hs->active_conns);
}

void hs_run(hs_server_t *hs, volatile sig_atomic_t *exitflag)
{
	while (exitflag == NULL || *exitflag == 0)
	{
		int wr = _hs_wait_fd(hs->listen_fd, 0, _HS_ACCEPT_TIMEOUT_MS);
		if (wr == 0)
		{
			continue;
		}
		if (wr < 0)
		{
			if (_hs_interrupted())
			{
				continue;
			}
			goto drain;
		}
		{
			intptr_t cfd = _hs_accept_one(hs->listen_fd);
			if (cfd < 0)
			{
				if (_hs_accept_transient())
				{
					continue;
				}
				goto drain;
			}
			if (hs->spawn == NULL)
			{
				hs_conn_t conn;
				_hs_handle_conn(hs, &conn, cfd);
			}
			else
			{
				_hs_conn_task_t *task;
				if (_hs_atomic_load(&hs->active_conns) >= _HS_MAX_CONNS)
				{
					_HS_CLOSE(cfd);
					continue;
				}
				task = (_hs_conn_task_t *)malloc(sizeof(*task));
				if (!task)
				{
					_HS_CLOSE(cfd);
					continue;
				}
				task->hs = hs;
				task->fd = cfd;
				(void)_hs_atomic_inc(&hs->active_conns);
				if (hs->spawn(_hs_conn_task_main, task, hs->spawn_user) != 0)
				{
					(void)_hs_atomic_dec(&hs->active_conns);
					free(task);
					_HS_CLOSE(cfd);
				}
			}
		}
	}
drain:
	while (_hs_atomic_load(&hs->active_conns) > 0)
	{
		(void)_hs_wait_fd(hs->listen_fd, 0, _HS_ACCEPT_TIMEOUT_MS);
	}
}
