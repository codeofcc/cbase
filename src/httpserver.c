/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : httpserver.c
 * @brief : 极简 HTTP/1.1 接入服务器实现：零 cogo 依赖、零线程，仅 libc + 平台 socket。
 *          全文件阻塞写法；在 cogo 协程 + netio hook 下阻塞 socket 自动挂起 = 异步，本文件不感知。
 * @author : codeofcc
 * @email :
 * @version : 1.6.0
 * @date : 2026/12/21
 * @note 修改记录:
 * - 初始化版本 2026.12.21（从 mediaserver/c server_http.c 抽出的通用接入层）
 * - 2026.12.21 增加 hs_set_spawn 连接任务调度（每连接独立状态 + 活跃连接计数/退出等待）
 * - 2026.12.21 请求/body/pending 改 cbase array 动态扩容（去 4096 上限）；支持 chunked 请求体；
 *   新增 hs_send_head_chunked + hs_send_end 流式响应；去掉路由/中间件/活跃连接固定上限
 * - 2026.12.21 增加 hs_static 静态文件映射（GET/HEAD、MIME、index.html、路径穿越防护）
 * - 2026.12.21 hs_add_handler 重命名为 hs_handle
 * - 2026.12.21 静态文件注册函数命名统一为 hs_static（去掉 add_ 前缀）
 * - 2026.12.21 增加 hs_static_asset 嵌入目录包映射（C23 #embed，低于 C23 不提供）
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
#include <sys/stat.h>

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

#define _HS_COMMON_METHOD_COUNT 9
#define _HS_ACCEPT_TIMEOUT_MS 100
#define _HS_RESP_NONE 0
#define _HS_RESP_HEAD 1
#define _HS_RESP_FULL 2
#define _HS_RESP_CHUNKED 3
#define _HS_RESP_DONE 4
/* 请求/响应 I/O 临时块大小（不是请求上限；缓冲用 cbase array 动态扩容） */
#define _HS_IO_CHUNK 4096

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

/* 嵌入目录包表项（hs_static_asset 注册时解析目录包生成） */
typedef struct _hs_asset_entry
{
	const char *path; /* 指向目录包内的路径字节（不以 NUL 结尾） */
	size_t path_len;
	const unsigned char *data; /* 指向目录包内的文件原始字节 */
	size_t size;
} _hs_asset_entry_t;

/* 静态文件/嵌入目录包映射上下文（hs_static / hs_static_asset 分配，hs_destroy 统一释放） */
typedef struct _hs_static_ctx
{
	char *prefix; /* URL 前缀（已去掉末尾 '/'，根为 "/"） */
	char *dir;    /* 本地根目录（hs_static；注册时拷贝） */
	int is_asset; /* 0=本地目录，1=嵌入目录包 */
	_hs_asset_entry_t *entries; /* 嵌入目录包索引（hs_static_asset） */
	size_t entry_count;
} _hs_static_ctx_t;

struct hs_conn
{
	intptr_t fd;
	int taken_over;
	int resp_mode;
	int head_sent;
	char *raw;     /* cbase array：请求头 +（解码后）body */
	char *parse;   /* cbase array：请求头解析副本（NUL 结尾） */
	char *pending; /* cbase array：请求后预读字节（动态，无 4096 上限） */
};

struct hs_server
{
	intptr_t listen_fd;
	int port;
	_hs_route_map_t *methods[_HS_COMMON_METHOD_COUNT]; /* 常用 9 个方法固定数组槽 */
	map(const char *, _hs_route_map_t *) *ext_methods;  /* 扩展方法名 → 内层 path→handler map */
	_hs_route_map_t *any_routes;                        /* NULL/"*" 任意方法 */
	_hs_midware_t *midwares; /* cbase array，无固定条数上限 */
	_hs_static_ctx_t **statics; /* cbase array：静态映射上下文，hs_destroy 释放 */
	hs_spawn_fn spawn;       /* NULL=默认单连接串行；非 NULL=每连接任务 */
	void *spawn_user;
	volatile long active_conns; /* 活跃连接任务数（跨线程原子访问，仅用于退出等待） */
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
 * 返回的指针都指向 head 内部。支持 Content-Length 或 Transfer-Encoding: chunked（仅单值 chunked）。 */
static int _hs_parse_request(char *head, size_t head_len, const char **method, const char **path, const char **query, size_t *body_len, int *chunked)
{
	char *line_end;
	char *sp1;
	char *sp2;
	char *target;
	char *qm;
	char *cur;
	size_t seen_cl = 0;
	size_t seen_te = 0;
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

	/* 头字段：逐行扫描，只识别 Content-Length / Transfer-Encoding，拒绝 Expect: 100-continue */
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
				if (v > ((size_t)-1 - (size_t)(*p - '0')) / 10)
				{
					return -1;
				}
				v = v * 10 + (size_t)(*p - '0');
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
			char *vs = colon + 1;
			char *ve = next;
			while (vs < ve && (*vs == ' ' || *vs == '	'))
			{
				vs++;
			}
			while (ve > vs && (ve[-1] == ' ' || ve[-1] == '	'))
			{
				ve--;
			}
			if (seen_te || !_hs_ci_equal(vs, (size_t)(ve - vs), "chunked"))
			{
				return -1;
			}
			seen_te = 1;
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
	if (seen_cl && seen_te)
	{
		return -1;
	}
	*body_len = seen_cl ? cl : 0;
	*chunked = seen_te ? 1 : 0;
	return 0;
}

/* ---- 动态缓冲读取（cbase array） ---- */
static int _hs_buf_append(char **buf, const void *data, size_t n)
{
	size_t before;
	if (n == 0)
	{
		return 0;
	}
	before = len(*buf);
	(void)_array_append((void **)buf, *buf, sizeof(char), (void *)data, n);
	return len(*buf) == before + n ? 0 : -1;
}

static int _hs_buf_nul_at(char **buf, size_t pos)
{
	if (pos < len(*buf))
	{
		(*buf)[pos] = '\0';
		return 0;
	}
	if (pos > len(*buf))
	{
		return -1;
	}
	{
		char z = '\0';
		return _hs_buf_append(buf, &z, 1);
	}
}

static int _hs_raw_recv_append(hs_conn_t *c, size_t *raw_len)
{
	char tmp[_HS_IO_CHUNK];
	long n = _hs_recv_some(c->fd, tmp, sizeof(tmp));
	if (n <= 0)
	{
		return -1;
	}
	if (_hs_buf_append(&c->raw, tmp, (size_t)n) != 0)
	{
		return -1;
	}
	*raw_len += (size_t)n;
	return 0;
}

/* 把 raw[head_len..] 的 chunked wire 数据原地解码到 raw[head_len..]（wpos <= rpos，memmove 安全），
 * 尾随 trailer 丢弃，消息结束后的多余字节（pipeline/takeover）存入 c->pending 动态数组。
 * 返回 0 时 *body_len_out=解码后字节数，c->raw[wpos] 已置 NUL。 */
static int _hs_read_chunked(hs_conn_t *c, size_t head_len, size_t *raw_len, size_t *body_len_out)
{
	size_t rpos = head_len;
	size_t wpos = head_len;

	for (;;)
	{
		/* 找 chunk-size 行 */
		for (;;)
		{
			const char *base = c->raw + rpos;
			size_t avail = *raw_len - rpos;
			const char *crlf = _hs_memfind(base, avail, "\r\n", 2);
			if (!crlf)
			{
				if (_hs_raw_recv_append(c, raw_len) != 0)
				{
					return -1;
				}
				continue;
			}
			{
				size_t line_len = (size_t)(crlf - base);
				size_t chunk_size = 0;
				size_t i = 0;
				int digits = 0;

				while (i < line_len)
				{
					char ch = base[i];
					size_t d;
					if (ch == ';')
					{
						break; /* chunk extension 忽略 */
					}
					if (ch >= '0' && ch <= '9')
					{
						d = (size_t)(ch - '0');
					}
					else if (ch >= 'a' && ch <= 'f')
					{
						d = (size_t)(ch - 'a' + 10);
					}
					else if (ch >= 'A' && ch <= 'F')
					{
						d = (size_t)(ch - 'A' + 10);
					}
					else
					{
						return -1;
					}
					if (chunk_size > ((size_t)-1 - d) / 16)
					{
						return -1;
					}
					chunk_size = chunk_size * 16 + d;
					digits++;
					i++;
				}
				if (digits == 0)
				{
					return -1;
				}
				rpos += line_len + 2;
				if (chunk_size == 0)
				{
					/* trailer 段：逐行吞到空行 */
					for (;;)
					{
						const char *tbase = c->raw + rpos;
						size_t tavail = *raw_len - rpos;
						const char *tcrlf = _hs_memfind(tbase, tavail, "\r\n", 2);
						if (!tcrlf)
						{
							if (_hs_raw_recv_append(c, raw_len) != 0)
							{
								return -1;
							}
							continue;
						}
						if (tcrlf == tbase)
						{
							rpos += 2;
							goto chunks_done;
						}
						rpos = (size_t)(tcrlf - c->raw) + 2;
					}
				}
				if (chunk_size > (size_t)-1 - rpos - 2)
				{
					return -1;
				}
				while (*raw_len < rpos + chunk_size + 2)
				{
					if (_hs_raw_recv_append(c, raw_len) != 0)
					{
						return -1;
					}
				}
				memmove(c->raw + wpos, c->raw + rpos, chunk_size);
				wpos += chunk_size;
				if (c->raw[rpos + chunk_size] != '\r' || c->raw[rpos + chunk_size + 1] != '\n')
				{
					return -1;
				}
				rpos += chunk_size + 2;
				break; /* 读下一个 chunk-size 行 */
			}
		}
	}

chunks_done:
	/* 消息结束后的多余字节留作 pending；raw 后面若还有 wire 字节不再当 body */
	array_clear(c->pending);
	if (*raw_len > rpos && _hs_buf_append(&c->pending, c->raw + rpos, *raw_len - rpos) != 0)
	{
		return -1;
	}
	if (_hs_buf_nul_at(&c->raw, wpos) != 0)
	{
		return -1;
	}
	*body_len_out = wpos - head_len;
	return 0;
}

/* 读一个完整请求：动态缓冲找 \r\n\r\n（请求头无固定上限），body 支持 Content-Length（无上限）或
 * Transfer-Encoding: chunked；头部读取阶段多读到的字节存 c->pending（动态）。失败返回 -1（调用方回 400）。 */
static int _hs_read_request(hs_conn_t *c, hs_request_t *req)
{
	size_t raw_len = 0;
	size_t head_len = 0;
	size_t body_len = 0;
	int chunked = 0;
	const char *method = NULL;
	const char *path = NULL;
	const char *query = NULL;

	for (;;)
	{
		const char *p = _hs_memfind(c->raw, raw_len, "\r\n\r\n", 4);
		if (p)
		{
			head_len = (size_t)(p - c->raw) + 4;
			break;
		}
		if (_hs_raw_recv_append(c, &raw_len) != 0)
		{
			return -1;
		}
	}
	array_clear(c->parse);
	if (_hs_buf_append(&c->parse, c->raw, head_len) != 0 || _hs_buf_nul_at(&c->parse, head_len) != 0)
	{
		return -1;
	}
	if (_hs_parse_request(c->parse, head_len, &method, &path, &query, &body_len, &chunked) != 0)
	{
		return -1;
	}
	if (chunked)
	{
		if (_hs_read_chunked(c, head_len, &raw_len, &body_len) != 0)
		{
			return -1;
		}
	}
	else
	{
		size_t req_end;
		size_t body_have;
		if (body_len > (size_t)-1 - head_len)
		{
			return -1;
		}
		req_end = head_len + body_len;
		body_have = raw_len - head_len;
		array_clear(c->pending);
		if (body_have > body_len)
		{
			size_t extra = body_have - body_len;
			if (_hs_buf_append(&c->pending, c->raw + req_end, extra) != 0)
			{
				return -1;
			}
		}
		while (raw_len < req_end)
		{
			size_t need = req_end - raw_len;
			size_t chunk = need < _HS_IO_CHUNK ? need : (size_t)_HS_IO_CHUNK;
			char tmp[_HS_IO_CHUNK];
			long n = _hs_recv_some(c->fd, tmp, chunk);
			if (n <= 0)
			{
				return -1;
			}
			if (_hs_buf_append(&c->raw, tmp, (size_t)n) != 0)
			{
				return -1;
			}
			raw_len += (size_t)n;
		}
		if (_hs_buf_nul_at(&c->raw, req_end) != 0)
		{
			return -1;
		}
	}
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
	cap = strlen(ct) + 160;
	hdr = (char *)malloc(cap);
	if (!hdr)
	{
		return -1;
	}
	if (mode == _HS_RESP_CHUNKED)
	{
		n = snprintf(hdr, cap, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nTransfer-Encoding: chunked\r\nConnection: keep-alive\r\n\r\n", status, _hs_status_text(status), ct);
	}
	else
	{
		n = snprintf(hdr, cap, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", status, _hs_status_text(status), ct, content_length);
	}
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
	c->resp_mode = mode;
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
		c->resp_mode = _HS_RESP_DONE;
		return 0;
	}
	if (_hs_send_all(c->fd, body, len) != 0)
	{
		return -1;
	}
	c->resp_mode = _HS_RESP_DONE;
	return 0;
}

int hs_respond_json(hs_conn_t *c, int status, const char *json)
{
	return hs_respond(c, status, "application/json", json, strlen(json));
}

int hs_send_head(hs_conn_t *c, int status, const char *content_type, size_t content_length)
{
	return _hs_begin_response(c, _HS_RESP_HEAD, status, content_type, content_length);
}

int hs_send_head_chunked(hs_conn_t *c, int status, const char *content_type)
{
	return _hs_begin_response(c, _HS_RESP_CHUNKED, status, content_type, 0);
}

int hs_send(hs_conn_t *c, const void *data, size_t len)
{
	if (c->taken_over || !c->head_sent)
	{
		return -1;
	}
	if (len == 0)
	{
		return c->resp_mode == _HS_RESP_HEAD || c->resp_mode == _HS_RESP_CHUNKED ? 0 : -1;
	}
	if (c->resp_mode == _HS_RESP_HEAD)
	{
		return _hs_send_all(c->fd, data, len) == 0 ? 0 : -1;
	}
	if (c->resp_mode == _HS_RESP_CHUNKED)
	{
		char prefix[32];
		int n = snprintf(prefix, sizeof(prefix), "%zx\r\n", len);
		if (n < 0 || (size_t)n >= sizeof(prefix))
		{
			return -1;
		}
		if (_hs_send_all(c->fd, prefix, (size_t)n) != 0)
		{
			return -1;
		}
		if (_hs_send_all(c->fd, data, len) != 0)
		{
			return -1;
		}
		return _hs_send_all(c->fd, "\r\n", 2) == 0 ? 0 : -1;
	}
	return -1;
}

int hs_send_end(hs_conn_t *c)
{
	if (c->taken_over || !c->head_sent || c->resp_mode != _HS_RESP_CHUNKED)
	{
		return -1;
	}
	if (_hs_send_all(c->fd, "0\r\n\r\n", 5) != 0)
	{
		return -1;
	}
	c->resp_mode = _HS_RESP_DONE;
	return 0;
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
		if (len(c->pending) > 0)
		{
			*pending = c->pending;
			*pending_len = len(c->pending);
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

static void _hs_free_static_ctx(_hs_static_ctx_t *ctx)
{
	if (ctx == NULL)
	{
		return;
	}
	free(ctx->prefix);
	free(ctx->dir);
	free(ctx->entries);
	free(ctx);
}

static void _hs_free_statics(hs_server_t *hs)
{
	size_t i;
	if (hs->statics == NULL)
	{
		return;
	}
	for (i = 0; i < len(hs->statics); i++)
	{
		_hs_free_static_ctx(hs->statics[i]);
	}
	array_unmake(hs->statics);
	hs->statics = NULL;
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
	_hs_free_statics(hs);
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
	_hs_free_statics(hs);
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

int hs_handle(hs_server_t *hs, const char *method, const char *path, hs_handler_fn fn, void *user)
{
	_hs_handler_t handler;
	_hs_route_map_t *routes = NULL;
	int is_new = 0;
	int idx;

	handler.fn = fn;
	handler.user = user;
	if (method == NULL || strcmp(method, "*") == 0)
	{
		return map_add(hs->any_routes, path, handler) != 0 ? 0 : -1;
	}
	idx = _hs_common_method_index(method);
	if (idx >= 0)
	{
		/* map_add 宏直接更新 methods[idx] 数组槽，无需手工写回 */
		return map_add(hs->methods[idx], path, handler) != 0 ? 0 : -1;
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
	return map_add(hs->ext_methods, method, routes) != 0 ? 0 : -1;
}

int hs_add_midware(hs_server_t *hs, hs_midware_fn fn, void *user)
{
	_hs_midware_t m;
	size_t before;
	m.fn = fn;
	m.user = user;
	before = len(hs->midwares);
	(void)_array_append((void **)&hs->midwares, hs->midwares, sizeof(*hs->midwares), NULL, 1);
	if (len(hs->midwares) != before + 1)
	{
		return -1;
	}
	hs->midwares[before] = m;
	return 0;
}

/* ---- 静态文件服务 ---- */
typedef struct _hs_mime_entry
{
	const char *ext;
	const char *type;
} _hs_mime_entry_t;

static const _hs_mime_entry_t _hs_mimes[] = {
	{ "html", "text/html; charset=utf-8" },
	{ "htm", "text/html; charset=utf-8" },
	{ "css", "text/css; charset=utf-8" },
	{ "js", "application/javascript; charset=utf-8" },
	{ "mjs", "application/javascript; charset=utf-8" },
	{ "json", "application/json; charset=utf-8" },
	{ "txt", "text/plain; charset=utf-8" },
	{ "md", "text/markdown; charset=utf-8" },
	{ "xml", "application/xml; charset=utf-8" },
	{ "svg", "image/svg+xml" },
	{ "png", "image/png" },
	{ "jpg", "image/jpeg" },
	{ "jpeg", "image/jpeg" },
	{ "gif", "image/gif" },
	{ "webp", "image/webp" },
	{ "avif", "image/avif" },
	{ "bmp", "image/bmp" },
	{ "ico", "image/x-icon" },
	{ "woff", "font/woff" },
	{ "woff2", "font/woff2" },
	{ "ttf", "font/ttf" },
	{ "otf", "font/otf" },
	{ "eot", "application/vnd.ms-fontobject" },
	{ "mp4", "video/mp4" },
	{ "webm", "video/webm" },
	{ "mov", "video/quicktime" },
	{ "mkv", "video/x-matroska" },
	{ "flv", "video/x-flv" },
	{ "ts", "video/mp2t" },
	{ "m3u8", "application/vnd.apple.mpegurl" },
	{ "mp3", "audio/mpeg" },
	{ "m4a", "audio/mp4" },
	{ "wav", "audio/wav" },
	{ "ogg", "audio/ogg" },
	{ "wasm", "application/wasm" },
	{ "pdf", "application/pdf" },
	{ "zip", "application/zip" },
	{ "gz", "application/gzip" },
	{ "tar", "application/x-tar" }
};

static char *_hs_strdup(const char *s)
{
	size_t n = strlen(s) + 1;
	char *p = (char *)malloc(n);
	if (p != NULL)
	{
		memcpy(p, s, n);
	}
	return p;
}

static int _hs_ascii_ieq(const char *a, const char *b)
{
	while (*a != '\0' && *b != '\0')
	{
		unsigned char ca = (unsigned char)*a++;
		unsigned char cb = (unsigned char)*b++;
		if (ca >= 'A' && ca <= 'Z')
		{
			ca = (unsigned char)(ca - 'A' + 'a');
		}
		if (cb >= 'A' && cb <= 'Z')
		{
			cb = (unsigned char)(cb - 'A' + 'a');
		}
		if (ca != cb)
		{
			return 0;
		}
	}
	return *a == '\0' && *b == '\0';
}

static const char *_hs_static_mime(const char *path)
{
	const char *last_sep = NULL;
	const char *p;
	const char *dot;
	const char *ext;
	size_t i;

	for (p = path; *p != '\0'; p++)
	{
		if (*p == '/' || *p == '\\')
		{
			last_sep = p;
		}
	}
	p = last_sep != NULL ? last_sep + 1 : path;
	dot = strrchr(p, '.');
	if (dot == NULL || dot[1] == '\0')
	{
		return "application/octet-stream";
	}
	ext = dot + 1;
	for (i = 0; i < sizeof(_hs_mimes) / sizeof(_hs_mimes[0]); i++)
	{
		if (_hs_ascii_ieq(ext, _hs_mimes[i].ext))
		{
			return _hs_mimes[i].type;
		}
	}
	return "application/octet-stream";
}

static void _hs_static_error(hs_conn_t *c, int is_head, int status, const char *body)
{
	size_t len = strlen(body);
	if (is_head)
	{
		(void)hs_send_head(c, status, "text/plain; charset=utf-8", len);
	}
	else
	{
		(void)hs_respond(c, status, "text/plain; charset=utf-8", body, len);
	}
}

static int _hs_static_relative(const char *prefix, const char *path, const char **out)
{
	size_t plen;
	if (strcmp(prefix, "/") == 0)
	{
		if (path[0] != '/')
		{
			return 0;
		}
		*out = path + 1;
		return 1;
	}
	plen = strlen(prefix);
	if (strncmp(path, prefix, plen) != 0)
	{
		return 0;
	}
	if (path[plen] == '\0')
	{
		*out = path + plen;
		return 1;
	}
	if (path[plen] != '/')
	{
		return 0;
	}
	*out = path + plen + 1;
	return 1;
}

static int _hs_static_hex(char ch)
{
	if (ch >= '0' && ch <= '9')
	{
		return ch - '0';
	}
	if (ch >= 'a' && ch <= 'f')
	{
		return ch - 'a' + 10;
	}
	if (ch >= 'A' && ch <= 'F')
	{
		return ch - 'A' + 10;
	}
	return -1;
}

/* 返回 0=合法；-1=%XX 非法（400）；-2=禁止字符/路径穿越（403） */
static int _hs_static_decode(const char *src, char *dst)
{
	size_t i = 0;
	size_t j = 0;
	const char *seg;

	while (src[i] != '\0')
	{
		unsigned char ch;
		if (src[i] == '%')
		{
			int hi;
			int lo;
			if (src[i + 1] == '\0' || src[i + 2] == '\0')
			{
				return -1;
			}
			hi = _hs_static_hex(src[i + 1]);
			lo = _hs_static_hex(src[i + 2]);
			if (hi < 0 || lo < 0)
			{
				return -1;
			}
			ch = (unsigned char)((hi << 4) | lo);
			i += 3;
		}
		else
		{
			ch = (unsigned char)src[i++];
		}
		if (ch == 0 || ch == '\\' || ch == ':')
		{
			return -2;
		}
		dst[j++] = (char)ch;
	}
	dst[j] = '\0';
	if (dst[0] == '/')
	{
		return -2;
	}
	seg = dst;
	while (*seg != '\0')
	{
		const char *end;
		if (*seg == '/')
		{
			seg++;
			continue;
		}
		end = seg;
		while (*end != '\0' && *end != '/')
		{
			end++;
		}
		if (end - seg >= 2 && seg[0] == '.' && seg[1] == '.')
		{
			return -2;
		}
		seg = end;
	}
	return 0;
}

static const _hs_asset_entry_t *_hs_asset_lookup(const _hs_static_ctx_t *ctx,
                                                 const char *rel, size_t rel_len)
{
	size_t i;
	for (i = 0; i < ctx->entry_count; i++)
	{
		const _hs_asset_entry_t *e = &ctx->entries[i];
		if (e->path_len == rel_len && memcmp(e->path, rel, rel_len) == 0)
		{
			return e;
		}
	}
	return NULL;
}

static void _hs_static_handler(hs_conn_t *c, const hs_request_t *req, void *user)
{
	_hs_static_ctx_t *ctx = (_hs_static_ctx_t *)user;
	int is_head = strcmp(req->method, "HEAD") == 0;
	const char *rel_src = NULL;
	char *rel = NULL;
	char *full = NULL;
	size_t rel_len;
	size_t dir_len;
	size_t full_len;
	size_t size;
	const char *mime;
	FILE *f;
	int rc;
#if defined(_WIN32) || defined(_WIN64)
	struct _stat64 st;
#else
	struct stat st;
#endif

	if (!_hs_static_relative(ctx->prefix, req->path, &rel_src))
	{
		_hs_static_error(c, is_head, 404, "not found\n");
		return;
	}
	rel_len = strlen(rel_src);
	rel = (char *)malloc(rel_len + 11); /* 预留追加 "index.html" */
	if (rel == NULL)
	{
		_hs_static_error(c, is_head, 500, "internal server error\n");
		return;
	}
	rc = _hs_static_decode(rel_src, rel);
	if (rc != 0)
	{
		free(rel);
		if (rc == -1)
		{
			_hs_static_error(c, is_head, 400, "bad request\n");
		}
		else
		{
			_hs_static_error(c, is_head, 403, "forbidden\n");
		}
		return;
	}
	rel_len = strlen(rel);
	if (rel_len == 0 || rel[rel_len - 1] == '/')
	{
		memcpy(rel + rel_len, "index.html", 11);
		rel_len += 10;
	}
	if (ctx->is_asset)
	{
		const _hs_asset_entry_t *asset = _hs_asset_lookup(ctx, rel, rel_len);
		if (asset == NULL)
		{
			free(rel);
			_hs_static_error(c, is_head, 404, "not found\n");
			return;
		}
		mime = _hs_static_mime(rel);
		if (hs_send_head(c, 200, mime, asset->size) != 0)
		{
			free(rel);
			return;
		}
		if (!is_head && asset->size > 0)
		{
			(void)hs_send(c, asset->data, asset->size);
		}
		free(rel);
		return;
	}
	dir_len = strlen(ctx->dir);
	full_len = dir_len + 1 + rel_len + 1;
	full = (char *)malloc(full_len);
	if (full == NULL)
	{
		free(rel);
		_hs_static_error(c, is_head, 500, "internal server error\n");
		return;
	}
	memcpy(full, ctx->dir, dir_len);
	full[dir_len] = '/';
	memcpy(full + dir_len + 1, rel, rel_len + 1);
	free(rel);

#if defined(_WIN32) || defined(_WIN64)
	if (_stat64(full, &st) != 0 || (st.st_mode & _S_IFREG) == 0)
	{
		free(full);
		_hs_static_error(c, is_head, 404, "not found\n");
		return;
	}
	size = (size_t)st.st_size;
#else
	if (stat(full, &st) != 0 || !S_ISREG(st.st_mode))
	{
		free(full);
		_hs_static_error(c, is_head, 404, "not found\n");
		return;
	}
	size = (size_t)st.st_size;
#endif
	mime = _hs_static_mime(full);
	f = fopen(full, "rb");
	free(full);
	if (f == NULL)
	{
		_hs_static_error(c, is_head, 404, "not found\n");
		return;
	}
	if (hs_send_head(c, 200, mime, size) != 0)
	{
		fclose(f);
		return;
	}
	if (!is_head)
	{
		char buf[16384];
		size_t remaining = size;
		while (remaining > 0)
		{
			size_t want = remaining < sizeof(buf) ? remaining : sizeof(buf);
			size_t got = fread(buf, 1, want, f);
			if (got == 0)
			{
				break;
			}
			if (hs_send(c, buf, got) != 0)
			{
				break;
			}
			remaining -= got;
		}
	}
	fclose(f);
}

static char *_hs_static_prefix_key(const char *prefix)
{
	size_t n = strlen(prefix);
	char *key;
	if (strcmp(prefix, "/") == 0)
	{
		key = (char *)malloc(3);
		if (key != NULL)
		{
			memcpy(key, "/*", 3);
		}
		return key;
	}
	key = (char *)malloc(n + 3);
	if (key == NULL)
	{
		return NULL;
	}
	memcpy(key, prefix, n);
	key[n] = '/';
	key[n + 1] = '*';
	key[n + 2] = '\0';
	return key;
}

static char *_hs_static_prefix_dup(const char *url_path)
{
	size_t plen = strlen(url_path);
	char *prefix;
	while (plen > 1 && url_path[plen - 1] == '/')
	{
		plen--;
	}
	if (plen == 0)
	{
		plen = 1;
	}
	prefix = (char *)malloc(plen + 1);
	if (prefix == NULL)
	{
		return NULL;
	}
	memcpy(prefix, url_path, plen);
	prefix[plen] = '\0';
	return prefix;
}

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L && defined(__has_embed)
static int _hs_asset_parse_size(const unsigned char *bundle, size_t limit,
                                size_t *pos, size_t *out)
{
	size_t p = *pos;
	size_t v = 0;
	int digits = 0;
	while (p < limit && bundle[p] >= '0' && bundle[p] <= '9')
	{
		size_t d = (size_t)(bundle[p] - '0');
		if (v > ((size_t)-1 - d) / 10)
		{
			return 0;
		}
		v = v * 10 + d;
		p++;
		digits++;
	}
	if (digits == 0)
	{
		return 0;
	}
	*pos = p;
	*out = v;
	return 1;
}

/* 解析一行文本索引；*end=1 表示空行（索引结束），成功返回 1，格式错误返回 0 */
static int _hs_asset_parse_line(const unsigned char *bundle, size_t limit, size_t *pos,
                                const unsigned char **path, size_t *path_len,
                                size_t *file_size, int *end)
{
	size_t p = *pos;
	size_t plen;
	size_t fsize;
	size_t i;
	const unsigned char *path_bytes;

	if (p >= limit)
	{
		return 0;
	}
	if (bundle[p] == '\n')
	{
		*pos = p + 1;
		*end = 1;
		return 1;
	}
	if (bundle[p] == '\r' && p + 1 < limit && bundle[p + 1] == '\n')
	{
		*pos = p + 2;
		*end = 1;
		return 1;
	}
	*end = 0;
	if (!_hs_asset_parse_size(bundle, limit, &p, &plen))
	{
		return 0;
	}
	if (p >= limit || bundle[p] != ' ')
	{
		return 0;
	}
	p++;
	if (!_hs_asset_parse_size(bundle, limit, &p, &fsize))
	{
		return 0;
	}
	if (p >= limit || bundle[p] != ' ')
	{
		return 0;
	}
	p++;
	if (plen == 0 || plen > limit - p)
	{
		return 0;
	}
	path_bytes = bundle + p;
	p += plen;
	if (path_bytes[0] == '/')
	{
		return 0;
	}
	for (i = 0; i < plen; i++)
	{
		unsigned char ch = path_bytes[i];
		if (ch == 0 || ch == '\\' || ch == ':')
		{
			return 0;
		}
	}
	i = 0;
	while (i < plen)
	{
		size_t j = i;
		while (j < plen && path_bytes[j] != '/')
		{
			j++;
		}
		if (j == i)
		{
			return 0; /* 空路径段 */
		}
		if (j - i >= 2 && path_bytes[i] == '.' && path_bytes[i + 1] == '.')
		{
			return 0;
		}
		i = j + 1;
	}
	if (p < limit && bundle[p] == '\r')
	{
		p++;
	}
	if (p >= limit || bundle[p] != '\n')
	{
		return 0;
	}
	p++;
	*path = path_bytes;
	*path_len = plen;
	*file_size = fsize;
	*pos = p;
	return 1;
}

static int _hs_asset_parse_bundle(const unsigned char *bundle, size_t bundle_size,
                                  _hs_asset_entry_t **out_entries, size_t *out_count)
{
	static const char magic[] = "CBASE_ASSET_DIR 1\n";
	size_t magic_len = sizeof(magic) - 1;
	size_t p;
	size_t data_start = 0;
	size_t count = 0;
	size_t data_off;
	size_t i;
	_hs_asset_entry_t *entries = NULL;

	if (bundle == NULL || bundle_size < magic_len ||
	    memcmp(bundle, magic, magic_len) != 0)
	{
		return -1;
	}
	p = magic_len;
	for (;;)
	{
		size_t next = p;
		const unsigned char *path;
		size_t path_len;
		size_t file_size;
		int end = 0;
		if (!_hs_asset_parse_line(bundle, bundle_size, &next, &path, &path_len,
		                          &file_size, &end))
		{
			return -1;
		}
		p = next;
		if (end)
		{
			data_start = p;
			break;
		}
		count++;
	}
	if (count > 0)
	{
		if (count > ((size_t)-1) / sizeof(*entries))
		{
			return -1;
		}
		entries = (_hs_asset_entry_t *)malloc(count * sizeof(*entries));
		if (entries == NULL)
		{
			return -1;
		}
	}
	p = magic_len;
	data_off = data_start;
	for (i = 0; i < count; i++)
	{
		size_t next = p;
		const unsigned char *path;
		size_t path_len;
		size_t file_size;
		int end = 0;
		if (!_hs_asset_parse_line(bundle, bundle_size, &next, &path, &path_len,
		                          &file_size, &end) || end || data_off > bundle_size ||
		    file_size > bundle_size - data_off)
		{
			free(entries);
			return -1;
		}
		entries[i].path = (const char *)path;
		entries[i].path_len = path_len;
		entries[i].data = bundle + data_off;
		entries[i].size = file_size;
		data_off += file_size;
		p = next;
	}
	if (data_off != bundle_size)
	{
		free(entries);
		return -1;
	}
	*out_entries = entries;
	*out_count = count;
	return 0;
}
#endif

static int _hs_static_register(hs_server_t *hs, _hs_static_ctx_t *ctx)
{
	char *prefix_key;
	size_t before;
	int rc = 0;

	if (hs->statics == NULL)
	{
		hs->statics = array_make(_hs_static_ctx_t *, 0, 0);
		if (hs->statics == NULL)
		{
			_hs_free_static_ctx(ctx);
			return -1;
		}
	}
	prefix_key = _hs_static_prefix_key(ctx->prefix);
	if (prefix_key == NULL)
	{
		_hs_free_static_ctx(ctx);
		return -1;
	}
	before = len(hs->statics);
	(void)_array_append((void **)&hs->statics, hs->statics, sizeof(*hs->statics), NULL, 1);
	if (len(hs->statics) != before + 1)
	{
		free(prefix_key);
		_hs_free_static_ctx(ctx);
		return -1;
	}
	hs->statics[before] = ctx;
	if (hs_handle(hs, "GET", ctx->prefix, _hs_static_handler, ctx) != 0)
	{
		rc = -1;
	}
	if (hs_handle(hs, "GET", prefix_key, _hs_static_handler, ctx) != 0)
	{
		rc = -1;
	}
	if (hs_handle(hs, "HEAD", ctx->prefix, _hs_static_handler, ctx) != 0)
	{
		rc = -1;
	}
	if (hs_handle(hs, "HEAD", prefix_key, _hs_static_handler, ctx) != 0)
	{
		rc = -1;
	}
	free(prefix_key);
	return rc;
}

int hs_static(hs_server_t *hs, const char *url_path, const char *file_dir)
{
	_hs_static_ctx_t *ctx;

	ctx = (_hs_static_ctx_t *)calloc(1, sizeof(*ctx));
	if (ctx == NULL)
	{
		return -1;
	}
	ctx->prefix = _hs_static_prefix_dup(url_path);
	if (ctx->prefix == NULL)
	{
		_hs_free_static_ctx(ctx);
		return -1;
	}
	ctx->dir = _hs_strdup(file_dir);
	if (ctx->dir == NULL)
	{
		_hs_free_static_ctx(ctx);
		return -1;
	}
	return _hs_static_register(hs, ctx);
}

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L && defined(__has_embed)
int hs_static_asset(hs_server_t *hs, const char *url_path,
                    const void *bundle, size_t bundle_size)
{
	_hs_static_ctx_t *ctx;

	ctx = (_hs_static_ctx_t *)calloc(1, sizeof(*ctx));
	if (ctx == NULL)
	{
		return -1;
	}
	ctx->prefix = _hs_static_prefix_dup(url_path);
	if (ctx->prefix == NULL)
	{
		_hs_free_static_ctx(ctx);
		return -1;
	}
	ctx->is_asset = 1;
	if (_hs_asset_parse_bundle((const unsigned char *)bundle, bundle_size,
	                           &ctx->entries, &ctx->entry_count) != 0)
	{
		_hs_free_static_ctx(ctx);
		return -1;
	}
	return _hs_static_register(hs, ctx);
}
#endif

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

static void _hs_conn_cleanup(hs_conn_t *c)
{
	if (c->raw)
	{
		array_unmake(c->raw);
	}
	if (c->parse)
	{
		array_unmake(c->parse);
	}
	if (c->pending)
	{
		array_unmake(c->pending);
	}
}

static int _hs_conn_init(hs_conn_t *c, intptr_t fd)
{
	memset(c, 0, sizeof(*c));
	c->fd = fd;
	c->raw = array_make(char, 0, 0);
	c->parse = array_make(char, 0, 0);
	c->pending = array_make(char, 0, 0);
	if (!c->raw || !c->parse || !c->pending)
	{
		_hs_conn_cleanup(c);
		return -1;
	}
	return 0;
}

static void _hs_handle_conn(hs_server_t *hs, hs_conn_t *c, intptr_t fd)
{
	hs_request_t req;
	size_t i;

	if (_hs_conn_init(c, fd) != 0)
	{
		_HS_CLOSE(fd);
		return;
	}
	_hs_set_nosigpipe(fd);
	if (_hs_read_request(c, &req) != 0)
	{
		(void)hs_respond(c, 400, "text/plain", "bad request\n", 12);
		_hs_close_conn_if_needed(c);
		goto done;
	}
	for (i = 0; i < len(hs->midwares); i++)
	{
		if (hs->midwares[i].fn(c, &req, hs->midwares[i].user) != 0)
		{
			_hs_close_conn_if_needed(c);
			goto done;
		}
	}
	{
		_hs_handler_t handler;
		if (_hs_find_handler(hs, req.method, req.path, &handler))
		{
			handler.fn(c, &req, handler.user);
			_hs_close_conn_if_needed(c);
			goto done;
		}
	}
	(void)hs_respond(c, 404, "text/plain", "not found\n", 10);
	_hs_close_conn_if_needed(c);
done:
	_hs_conn_cleanup(c);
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
