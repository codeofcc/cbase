/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : httpserver_test.c
 * @brief : httpserver 模块测试（绑定/路由/中间件/解析/响应/接管/上限/exitflag 退出）
 * @author : codeofcc
 * @email :
 * @version : 1.1.0
 * @date : 2026/12/21
 * @note 修改记录:
 * - 初始化版本 2026.12.21
 * - 2026.12.21 增加 hs_set_spawn 并发任务/调度失败/64 连接上限/退出排空测试
 **********************************************************************************************************************/
#if defined(_MSC_VER)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#endif

#if defined(_WIN32) || defined(_WIN64)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#define TEST_SOCK(fd) ((SOCKET)(fd))
#define TEST_CLOSE(fd) closesocket(TEST_SOCK(fd))
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define TEST_SOCK(fd) ((int)(fd))
#define TEST_CLOSE(fd) close(TEST_SOCK(fd))
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "httpserver.h"
#include "thread.h"

static int g_failures = 0;

#define CHECK(condition, message)                                   \
	do                                                              \
	{                                                               \
		if (!(condition))                                           \
		{                                                           \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, message); \
			g_failures++;                                           \
		}                                                           \
	} while (0)

/* ---- 客户端测试工具 ---- */
static int test_send_all(intptr_t fd, const void *data, size_t len)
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
		n = (long)send(TEST_SOCK(fd), p + off, (int)chunk, 0);
#else
		n = (long)send(TEST_SOCK(fd), p + off, chunk, 0);
#endif
		if (n <= 0)
		{
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

/* 发一段原始 HTTP 请求，读回全部响应到 resp（NUL 结尾）；返回收到字节数，-1=连接/发送失败 */
static int http_request(int port, const char *req, size_t req_len, char *resp, size_t resp_cap)
{
	intptr_t fd = -1;
	struct sockaddr_in a;
	int got = 0;
	char tmp[1024];
	if (resp_cap == 0)
	{
		return -1;
	}
	resp[0] = 0;
#if defined(_WIN32) || defined(_WIN64)
	{
		SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
		if (s == INVALID_SOCKET)
		{
			return -1;
		}
		fd = (intptr_t)s;
	}
#else
	{
		int s = socket(AF_INET, SOCK_STREAM, 0);
		if (s < 0)
		{
			return -1;
		}
		fd = (intptr_t)s;
	}
#endif
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(TEST_SOCK(fd), (struct sockaddr *)&a, sizeof(a)) != 0)
	{
		TEST_CLOSE(fd);
		return -1;
	}
	if (test_send_all(fd, req, req_len) != 0)
	{
		TEST_CLOSE(fd);
		return -1;
	}
	for (;;)
	{
		long n;
#if defined(_WIN32) || defined(_WIN64)
		n = (long)recv(TEST_SOCK(fd), tmp, (int)sizeof(tmp), 0);
#else
		n = (long)recv(TEST_SOCK(fd), tmp, sizeof(tmp), 0);
#endif
		if (n <= 0)
		{
			break;
		}
		if ((size_t)got + (size_t)n >= resp_cap)
		{
			break;
		}
		memcpy(resp + got, tmp, (size_t)n);
		got += (int)n;
	}
	TEST_CLOSE(fd);
	resp[got] = 0;
	return got;
}

static int http_get(int port, const char *path, char *resp, size_t resp_cap)
{
	char req[512];
	int n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: t\r\n\r\n", path);
	return http_request(port, req, (size_t)n, resp, resp_cap);
}

static int find_header_end(const char *resp, int len)
{
	const char *p = strstr(resp, "\r\n\r\n");
	if (!p)
	{
		return -1;
	}
	if ((int)(p - resp) + 4 > len)
	{
		return -1;
	}
	return (int)(p - resp) + 4;
}

static int body_equals(const char *resp, int len, const char *body, int body_len)
{
	int off = find_header_end(resp, len);
	if (off < 0)
	{
		return 0;
	}
	if (len - off != body_len)
	{
		return 0;
	}
	return memcmp(resp + off, body, (size_t)body_len) == 0;
}

/* ---- 服务器线程 ---- */
typedef struct
{
	hs_server_t *hs;
	volatile sig_atomic_t exitflag;
	volatile int done;
} srv_ctx_t;

static TINT srv_thread(void *arg)
{
	srv_ctx_t *x = (srv_ctx_t *)arg;
	hs_run(x->hs, &x->exitflag);
	x->done = 1;
	return 0;
}

static void srv_start(srv_ctx_t *x, Thread *th, hs_server_t *hs)
{
	x->hs = hs;
	x->exitflag = 0;
	x->done = 0;
	thread_create(th, srv_thread, x);
}

/* 只置 exitflag，由 hs_run 的 100ms 轮询超时自行退出（不再依赖额外连接唤醒） */
static void srv_stop(srv_ctx_t *x, Thread *th)
{
	x->exitflag = 1;
	thread_join(*th, 0);
}

/* ---- spawn 钩子测试替身 ---- */
typedef struct test_spawn_item
{
	hs_task_fn fn;
	void *arg;
} test_spawn_item_t;

static Mutex g_spawn_mtx;
static int g_spawn_queue_mode = 0;
static int g_spawn_fail_next = 0;
static int g_spawn_calls = 0;
static int g_spawn_queue_n = 0;
static hs_task_fn g_spawn_queue_fn[64];
static void *g_spawn_queue_arg[64];

static TINT test_spawn_worker(void *arg)
{
	test_spawn_item_t *it = (test_spawn_item_t *)arg;
	hs_task_fn fn = it->fn;
	void *targ = it->arg;
	free(it);
	fn(targ);
	return 0;
}

static int test_spawn(hs_task_fn fn, void *arg, void *user)
{
	test_spawn_item_t *it;
	Thread th;
	int fail = 0;
	int queued = 0;

	(void)user;
	mutex_lock(&g_spawn_mtx);
	g_spawn_calls++;
	if (g_spawn_fail_next > 0)
	{
		g_spawn_fail_next--;
		fail = 1;
	}
	else if (g_spawn_queue_mode)
	{
		if (g_spawn_queue_n < 64)
		{
			g_spawn_queue_fn[g_spawn_queue_n] = fn;
			g_spawn_queue_arg[g_spawn_queue_n] = arg;
			g_spawn_queue_n++;
			queued = 1;
		}
		else
		{
			fail = 1;
		}
	}
	mutex_unlock(&g_spawn_mtx);
	if (fail)
	{
		return -1;
	}
	if (queued)
	{
		return 0;
	}
	it = (test_spawn_item_t *)malloc(sizeof(*it));
	if (!it)
	{
		return -1;
	}
	it->fn = fn;
	it->arg = arg;
	if (thread_create(&th, test_spawn_worker, it) != 0)
	{
		free(it);
		return -1;
	}
	thread_detach(th);
	return 0;
}

static void spawn_reset(void)
{
	mutex_lock(&g_spawn_mtx);
	g_spawn_queue_mode = 0;
	g_spawn_fail_next = 0;
	g_spawn_calls = 0;
	g_spawn_queue_n = 0;
	mutex_unlock(&g_spawn_mtx);
}

/* ---- 客户端线程 ---- */
typedef struct test_client_ctx
{
	int port;
	const char *request;
	char resp[1024];
	volatile int done;
	int rc;
} test_client_ctx_t;

static TINT test_client_thread(void *arg)
{
	test_client_ctx_t *x = (test_client_ctx_t *)arg;
	x->rc = http_request(x->port, x->request, strlen(x->request), x->resp, sizeof(x->resp));
	x->done = 1;
	return 0;
}

static intptr_t test_connect_raw(int port)
{
	intptr_t fd = -1;
	struct sockaddr_in a;
#if defined(_WIN32) || defined(_WIN64)
	{
		SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
		if (s == INVALID_SOCKET)
		{
			return -1;
		}
		fd = (intptr_t)s;
	}
#else
	{
		int s = socket(AF_INET, SOCK_STREAM, 0);
		if (s < 0)
		{
			return -1;
		}
		fd = (intptr_t)s;
	}
#endif
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(TEST_SOCK(fd), (struct sockaddr *)&a, sizeof(a)) != 0)
	{
		TEST_CLOSE(fd);
		return -1;
	}
	return fd;
}

static int test_wait_peer_closed(intptr_t fd, int timeout_ms)
{
	fd_set rfds;
	struct timeval tv;
	int r;
	char b;
	int n;

	FD_ZERO(&rfds);
	FD_SET(TEST_SOCK(fd), &rfds);
	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;
#if defined(_WIN32) || defined(_WIN64)
	r = select(0, &rfds, NULL, NULL, &tv);
#else
	r = select((int)TEST_SOCK(fd) + 1, &rfds, NULL, NULL, &tv);
#endif
	if (r <= 0)
	{
		return 0;
	}
	n = (int)recv(TEST_SOCK(fd), &b, 1, 0);
	return n <= 0;
}

/* ---- 路由/响应回调 ---- */
static char g_last_query[128];
static char g_last_path[128];
static size_t g_last_body_len = 999;
static char g_last_body_first = '?';
static int g_raw_ok = 0;

static void on_hello(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	snprintf(g_last_query, sizeof(g_last_query), "%s", req->query);
	snprintf(g_last_path, sizeof(g_last_path), "%s", req->path);
	g_last_body_len = req->body_len;
	g_last_body_first = req->body[0];
	g_raw_ok = req->raw[req->head_len] == '\0' && req->head_len > 0 && strncmp(req->raw, "GET /hello?x=1 HTTP/1.1\r\n", 24) == 0;
	hs_respond(c, 200, "text/plain", "hello", 5);
}

static unsigned char g_echo_body[32];
static size_t g_echo_len = 0;

static void on_echo(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	g_echo_len = req->body_len;
	if (g_echo_len > sizeof(g_echo_body))
	{
		g_echo_len = sizeof(g_echo_body);
	}
	memcpy(g_echo_body, req->body, g_echo_len);
	hs_respond(c, 200, "application/octet-stream", req->body, req->body_len);
}

static void on_json(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond_json(c, 200, "{\"ok\":true}");
}

static int g_send_before_head = 0;
static int g_second_head = 0;
static int g_respond_after_chunk = 0;

static void on_chunk(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	g_send_before_head = hs_send(c, "x", 1);
	if (hs_send_head(c, 200, "text/plain", 6) == 0)
	{
		(void)hs_send(c, "abc", 3);
		(void)hs_send(c, "def", 3);
	}
	g_second_head = hs_send_head(c, 200, "text/plain", 0);
	g_respond_after_chunk = hs_respond(c, 200, "text/plain", "z", 1);
}

static int g_double_second = 0;
static int g_takeover_after_resp = 0;

static void on_double(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	(void)hs_respond(c, 200, "text/plain", "one", 3);
	g_double_second = hs_respond(c, 200, "text/plain", "two", 3);
	g_takeover_after_resp = hs_takeover(c, NULL, NULL) == (intptr_t)-1 ? -1 : 0;
}

static void on_octet(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, NULL, "x", 1);
}

static int g_any_hits = 0;

static void on_any(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)req;
	(void)user;
	g_any_hits++;
	hs_respond(c, 200, "text/plain", "any", 3);
}

static char g_prefix_path[128];

static void on_prefix(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	snprintf(g_prefix_path, sizeof(g_prefix_path), "%s", req->path);
	hs_respond(c, 200, "text/plain", "pref", 4);
}

static int g_second_hits = 0;

static void on_first(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, "text/plain", "first", 5);
}

static void on_second(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	g_second_hits++;
	hs_respond(c, 200, "text/plain", "second", 6);
}

static void on_same_get(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, "text/plain", "same-get", 8);
}

static void on_same_post(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, "text/plain", "same-post", 9);
}

static void on_copy(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, "text/plain", "copy", 4);
}

static void on_ext(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, "text/plain", "ext", 3);
}

/* ---- 参数/上限测试回调用 ---- */
static void on_dummy(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	hs_respond(c, 200, "text/plain", "d", 1);
}

static int mw_dummy(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)c;
	(void)req;
	(void)user;
	return 0;
}

/* ---- 1. 创建参数与注册上限 ---- */
static void test_create_and_limits(void)
{
	hs_server_t *hs;
	hs_server_t *hs2;
	int i;
	int ok;
	int port;
	int port2;

	CHECK(hs_create("999.1.1.1", 0) == NULL, "invalid IPv4 999");
	CHECK(hs_create("127.0.0.1.1", 0) == NULL, "invalid IPv4 five parts");
	CHECK(hs_create("127.0.0", 0) == NULL, "invalid IPv4 three parts");
	CHECK(hs_create("127.0.0.1.", 0) == NULL, "invalid IPv4 trailing dot");
	CHECK(hs_create("localhost", 0) == NULL, "invalid IPv4 hostname");
	CHECK(hs_create("127.0.0.1", -1) == NULL, "port < 0");
	CHECK(hs_create("127.0.0.1", 65536) == NULL, "port > 65535");
	CHECK(hs_create("127.0.0.1", 999999) == NULL, "port huge");

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "create specific IPv4 ephemeral port");
	if (hs)
	{
		port = hs_port(hs);
		CHECK(port > 0 && port <= 65535, "hs_port returns valid ephemeral port");
		hs2 = hs_create("127.0.0.1", 0);
		CHECK(hs2 != NULL, "create second ephemeral server");
		if (hs2)
		{
			port2 = hs_port(hs2);
			CHECK(port2 > 0 && port2 <= 65535, "second hs_port valid");
			CHECK(port != port2, "two servers get distinct ephemeral ports");
			hs_destroy(hs2);
		}
		hs_destroy(hs);
	}
	hs = hs_create(NULL, 0);
	CHECK(hs != NULL && hs_port(hs) > 0, "create NULL bind_ip -> INADDR_ANY");
	if (hs)
	{
		hs_destroy(hs);
	}
	hs = hs_create("", 0);
	CHECK(hs != NULL && hs_port(hs) > 0, "create empty bind_ip -> INADDR_ANY");
	if (hs)
	{
		hs_destroy(hs);
	}
	hs = hs_create("0.0.0.0", 0);
	CHECK(hs != NULL && hs_port(hs) > 0, "create 0.0.0.0 -> INADDR_ANY");
	if (hs)
	{
		hs_destroy(hs);
	}

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "create for limits");
	if (!hs)
	{
		return;
	}
	ok = 1;
	for (i = 0; i < 64; i++)
	{
		if (hs_add_handler(hs, "GET", "/cap", on_dummy, NULL) != 0)
		{
			ok = 0;
		}
	}
	CHECK(ok, "64 routes accepted");
	CHECK(hs_add_handler(hs, "GET", "/cap", on_dummy, NULL) == -1, "65th route rejected");
	ok = 1;
	for (i = 0; i < 16; i++)
	{
		if (hs_add_midware(hs, mw_dummy, NULL) != 0)
		{
			ok = 0;
		}
	}
	CHECK(ok, "16 middleware accepted");
	CHECK(hs_add_midware(hs, mw_dummy, NULL) == -1, "17th middleware rejected");
	hs_destroy(hs);
}

/* ---- 2. 路由、解析、响应接口 ---- */
static void test_routes_and_responses(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread th;
	char resp[4096];
	char req[512];
	char method_buf[16];
	char path_buf[32];
	int port;
	int n;
	int rl;
	const char bin[4] = { 1, 0, 2, 3 };
	const char hdr[] = "POST /echo HTTP/1.1\r\nHost: t\r\ncOnTeNt-LeNgTh: 4\r\n\r\n";

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(routes)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(port > 0, "routes server port");
	CHECK(hs_add_handler(hs, "GET", "/hello", on_hello, NULL) == 0, "add /hello");
	CHECK(hs_add_handler(hs, "POST", "/echo", on_echo, NULL) == 0, "add /echo");
	CHECK(hs_add_handler(hs, "GET", "/json", on_json, NULL) == 0, "add /json");
	CHECK(hs_add_handler(hs, "GET", "/chunk", on_chunk, NULL) == 0, "add /chunk");
	CHECK(hs_add_handler(hs, "GET", "/double", on_double, NULL) == 0, "add /double");
	CHECK(hs_add_handler(hs, "GET", "/octet", on_octet, NULL) == 0, "add /octet");
	CHECK(hs_add_handler(hs, NULL, "/any", on_any, NULL) == 0, "add /any (any method)");
	CHECK(hs_add_handler(hs, "GET", "/assets/*", on_prefix, NULL) == 0, "add /assets/*");
	CHECK(hs_add_handler(hs, "GET", "/dup", on_first, NULL) == 0, "add /dup first");
	CHECK(hs_add_handler(hs, "GET", "/dup", on_second, NULL) == 0, "add /dup second");
	CHECK(hs_add_handler(hs, "GET", "/same", on_same_get, NULL) == 0, "add GET /same");
	CHECK(hs_add_handler(hs, "POST", "/same", on_same_post, NULL) == 0, "add POST /same");
	strcpy(method_buf, "GET");
	strcpy(path_buf, "/copy");
	CHECK(hs_add_handler(hs, method_buf, path_buf, on_copy, NULL) == 0, "add /copy");
	strcpy(method_buf, "PROPFIND");
	strcpy(path_buf, "/prop");
	CHECK(hs_add_handler(hs, method_buf, path_buf, on_ext, NULL) == 0, "add extension PROPFIND /prop");
	CHECK(hs_add_handler(hs, "PROPFIND", "/prop2", on_ext, NULL) == 0, "add PROPFIND /prop2");
	CHECK(hs_add_handler(hs, "PROPFIND", "/prop3", on_ext, NULL) == 0, "add PROPFIND /prop3");
	CHECK(hs_add_handler(hs, "PROPFIND", "/prop4", on_ext, NULL) == 0, "add PROPFIND /prop4 (inner map resize)");
	CHECK(hs_add_handler(hs, "QUERY", "/q", on_ext, NULL) == 0, "add extension QUERY /q");
	CHECK(hs_add_handler(hs, "MKCOL", "/m", on_ext, NULL) == 0, "add extension MKCOL /m");
	CHECK(hs_add_handler(hs, "SEARCH", "/s", on_ext, NULL) == 0, "add extension SEARCH /s (outer map resize)");
	CHECK(hs_add_handler(hs, "PATCH", "/patch", on_ext, NULL) == 0, "add common PATCH /patch");
	strcpy(method_buf, "XXX");
	strcpy(path_buf, "/mutated");
	CHECK(memcmp(path_buf, "/mutated", 9) == 0, "mutate original buffers after register");

	srv_start(&ctx, &th, hs);

	n = http_get(port, "/hello?x=1", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 200 OK\r\n") != NULL, "GET /hello 200");
	CHECK(n > 0 && body_equals(resp, n, "hello", 5), "GET /hello body");
	CHECK(strstr(resp, "Content-Type: text/plain\r\n") != NULL, "GET /hello content-type");
	CHECK(strstr(resp, "Content-Length: 5\r\n") != NULL, "GET /hello content-length");
	CHECK(strstr(resp, "Connection: close\r\n") != NULL, "GET /hello connection close");
	CHECK(strcmp(g_last_query, "x=1") == 0, "query split off path");
	CHECK(strcmp(g_last_path, "/hello") == 0, "path excludes query");
	CHECK(g_last_body_len == 0 && g_last_body_first == '\0', "no Content-Length -> empty body NUL");
	CHECK(g_raw_ok, "raw NUL at head_len and original header bytes");

	n = http_get(port, "/json", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "Content-Type: application/json\r\n") != NULL && body_equals(resp, n, "{\"ok\":true}", 11), "respond_json");

	n = http_get(port, "/chunk", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "Content-Length: 6\r\n") != NULL && body_equals(resp, n, "abcdef", 6), "send_head + send x2");
	CHECK(g_send_before_head == -1, "hs_send before hs_send_head fails");
	CHECK(g_second_head == -1, "second hs_send_head fails");
	CHECK(g_respond_after_chunk == -1, "hs_respond after send_head fails");

	n = http_get(port, "/double", resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "one", 3), "first hs_respond succeeds");
	CHECK(g_double_second == -1, "second hs_respond fails");
	CHECK(g_takeover_after_resp == -1, "hs_takeover after response fails");

	n = http_get(port, "/octet", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "Content-Type: application/octet-stream\r\n") != NULL && body_equals(resp, n, "x", 1), "NULL content-type -> octet-stream");

	n = http_get(port, "/assets/a/b.txt", resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "pref", 4) && strcmp(g_prefix_path, "/assets/a/b.txt") == 0, "prefix route deep path");
	n = http_get(port, "/assets/", resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "pref", 4) && strcmp(g_prefix_path, "/assets/") == 0, "prefix route matches prefix itself");
	n = http_get(port, "/asset", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 404 Not Found\r\n") != NULL, "prefix route no false match");

	rl = snprintf(req, sizeof(req), "GET /dup HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "second", 6), "duplicate route last wins (map overwrite)");
	CHECK(g_second_hits == 1, "second duplicate handler called");

	n = http_get(port, "/same", resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "same-get", 8), "same path GET map");
	rl = snprintf(req, sizeof(req), "POST /same HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "same-post", 9), "same path POST separate method map");

	rl = snprintf(req, sizeof(req), "POST /assets/a HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 404 Not Found\r\n") != NULL, "prefix route only in GET map");

	rl = snprintf(req, sizeof(req), "GET /copy HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "copy", 4), "registered strings copied");

	rl = snprintf(req, sizeof(req), "PROPFIND /prop HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "ext", 3), "extension method PROPFIND route");

	rl = snprintf(req, sizeof(req), "PROPFIND /prop4 HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "ext", 3), "extension inner map survives resize");

	rl = snprintf(req, sizeof(req), "SEARCH /s HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "ext", 3), "extension outer map survives resize");

	rl = snprintf(req, sizeof(req), "PATCH /patch HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "ext", 3), "common PATCH array slot route");

	rl = snprintf(req, sizeof(req), "GET /prop HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 404 Not Found\r\n") != NULL, "extension route isolated from GET map");

	memcpy(req, hdr, strlen(hdr));
	memcpy(req + strlen(hdr), bin, 4);
	n = http_request(port, req, strlen(hdr) + 4, resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "Content-Length: 4\r\n") != NULL, "binary echo content-length");
	CHECK(n > 0 && body_equals(resp, n, bin, 4), "binary echo body with NUL");
	CHECK(g_echo_len == 4 && memcmp(g_echo_body, bin, 4) == 0, "handler sees binary request body");

	n = http_get(port, "/any", resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "any", 3), "any-method route GET");
	rl = snprintf(req, sizeof(req), "DELETE /any HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "any", 3), "any-method route DELETE");
	rl = snprintf(req, sizeof(req), "PROPFIND /any HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "any", 3), "any-method route extension fallback");
	CHECK(g_any_hits == 3, "any-method handler hits");

	n = http_get(port, "/nope", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 404 Not Found\r\n") != NULL, "404 unmatched");
	CHECK(n > 0 && strstr(resp, "Content-Type: text/plain\r\n") != NULL, "404 content-type");
	CHECK(n > 0 && body_equals(resp, n, "not found\n", 10), "404 body");

	rl = snprintf(req, sizeof(req), "POST /hello HTTP/1.1\r\nHost: t\r\n\r\n");
	n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 404 Not Found\r\n") != NULL, "method mismatch -> 404");

	srv_stop(&ctx, &th);
	hs_destroy(hs);
}

/* ---- 3. 中间件 ---- */
static int g_mw_order[8];
static int g_mw_count = 0;
static int g_guarded_calls = 0;

static int mw_first(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)c;
	(void)req;
	(void)user;
	if (g_mw_count < 8)
	{
		g_mw_order[g_mw_count] = 1;
	}
	g_mw_count++;
	return 0;
}

static int mw_second(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	if (g_mw_count < 8)
	{
		g_mw_order[g_mw_count] = 2;
	}
	g_mw_count++;
	if (strcmp(req->path, "/deny") == 0)
	{
		(void)hs_respond(c, 403, "text/plain", "no", 2);
		return 1;
	}
	return 0;
}

static void on_guarded(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)req;
	(void)user;
	g_guarded_calls++;
	hs_respond(c, 200, "text/plain", "ok", 2);
}

static void test_middleware(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread th;
	char resp[2048];
	int port;
	int n;

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(middleware)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(port > 0, "middleware server port");
	CHECK(hs_add_midware(hs, mw_first, NULL) == 0, "add mw first");
	CHECK(hs_add_midware(hs, mw_second, NULL) == 0, "add mw second");
	CHECK(hs_add_handler(hs, "GET", "/guard", on_guarded, NULL) == 0, "add /guard");
	CHECK(hs_add_handler(hs, "GET", "/deny", on_guarded, NULL) == 0, "add /deny");
	srv_start(&ctx, &th, hs);

	g_mw_count = 0;
	g_guarded_calls = 0;
	memset(g_mw_order, 0, sizeof(g_mw_order));
	n = http_get(port, "/guard", resp, sizeof(resp));
	CHECK(n > 0 && body_equals(resp, n, "ok", 2), "middleware pass response");
	CHECK(g_mw_count == 2 && g_mw_order[0] == 1 && g_mw_order[1] == 2, "middleware order 1 then 2");
	CHECK(g_guarded_calls == 1, "handler called after middleware pass");

	g_mw_count = 0;
	g_guarded_calls = 0;
	n = http_get(port, "/deny", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 403 Forbidden\r\n") != NULL, "middleware intercept 403");
	CHECK(n > 0 && body_equals(resp, n, "no", 2), "middleware intercept body");
	CHECK(g_mw_count == 2, "intercept stops after second middleware");
	CHECK(g_guarded_calls == 0, "handler skipped on middleware intercept");

	g_mw_count = 0;
	g_guarded_calls = 0;
	n = http_get(port, "/missing", resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 404 Not Found\r\n") != NULL, "404 after middleware pass");
	CHECK(g_mw_count == 2 && g_guarded_calls == 0, "middleware runs before 404");

	srv_stop(&ctx, &th);
	hs_destroy(hs);
}

/* ---- 4. 畸形请求 -> 400 ---- */
static int g_ok_hits = 0;

static void on_ok(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)user;
	(void)req;
	g_ok_hits++;
	hs_respond(c, 200, "text/plain", "ok", 2);
}

static void expect_bad(int port, const char *req, size_t len, const char *label)
{
	char resp[1024];
	int n = http_request(port, req, len, resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 400 Bad Request\r\n") != NULL, label);
	CHECK(n > 0 && strstr(resp, "Content-Type: text/plain\r\n") != NULL, label);
	CHECK(n > 0 && body_equals(resp, n, "bad request\n", 12), label);
}

static void test_bad_requests(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread th;
	int port;
	int i;

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(bad)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(port > 0, "bad server port");
	CHECK(hs_add_handler(hs, "GET", "/ok", on_ok, NULL) == 0, "add /ok");
	srv_start(&ctx, &th, hs);

	g_ok_hits = 0;
	{
		static const char req[] = "BADREQ\r\n\r\n";
		expect_bad(port, req, strlen(req), "bad request line");
	}
	{
		static const char req[] = "GET /ok HTTP/1.0\r\nHost: t\r\n\r\n";
		expect_bad(port, req, strlen(req), "HTTP/1.0 rejected");
	}
	{
		static const char req[] = "GET ok HTTP/1.1\r\nHost: t\r\n\r\n";
		expect_bad(port, req, strlen(req), "target without slash rejected");
	}
	{
		static const char req[] = "GET /ok HTTP/1.1 EXTRA\r\nHost: t\r\n\r\n";
		expect_bad(port, req, strlen(req), "extra token after version rejected");
	}
	{
		static const char req[] = "GET /ok HTTP/1.1\r\nHost: t\r\nNoColonLine\r\n\r\n";
		expect_bad(port, req, strlen(req), "header without colon rejected");
	}
	{
		static const char req[] = "GET /ok HTTP/1.1\r\nHost: t\r\nContent-Length: 0\r\nContent-Length: 0\r\n\r\n";
		expect_bad(port, req, strlen(req), "duplicate Content-Length rejected");
	}
	{
		static const char req[] = "GET /ok HTTP/1.1\r\nHost: t\r\nContent-Length: abc\r\n\r\n";
		expect_bad(port, req, strlen(req), "non-numeric Content-Length rejected");
	}
	{
		static const char req[] = "GET /ok HTTP/1.1\r\nHost: t\r\nContent-Length: -1\r\n\r\n";
		expect_bad(port, req, strlen(req), "negative Content-Length rejected");
	}
	{
		static const char req[] = "POST /ok HTTP/1.1\r\nHost: t\r\nContent-Length: 4097\r\n\r\n";
		expect_bad(port, req, strlen(req), "body > 4096 rejected");
	}
	{
		static const char req[] = "POST /ok HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n";
		expect_bad(port, req, strlen(req), "Transfer-Encoding rejected");
	}
	{
		static const char req[] = "POST /ok HTTP/1.1\r\nHost: t\r\nExpect: 100-continue\r\nContent-Length: 0\r\n\r\n";
		expect_bad(port, req, strlen(req), "Expect 100-continue rejected");
	}
	{
		/* 头正好 4096 字节但没有结尾空行 -> 超限/畸形 */
		char big[4096];
		const char *prefix = "GET /ok HTTP/1.1\r\n";
		size_t plen = strlen(prefix);
		memset(big, 'A', sizeof(big));
		memcpy(big, prefix, plen);
		expect_bad(port, big, sizeof(big), "4096-byte header without terminator rejected");
	}
	{
		/* 合法 4096 字节头（含 \r\n\r\n）应正常 200：用长 header 填满上限 */
		char req[4096 + 64];
		const char *p1 = "GET /ok HTTP/1.1\r\nHost: t\r\nX-Fill: ";
		size_t l1 = strlen(p1);
		size_t fill_len;
		int rl;
		memcpy(req, p1, l1);
		fill_len = 4096 - l1 - 4;
		memset(req + l1, 'b', fill_len);
		memcpy(req + l1 + fill_len, "\r\n\r\n", 4);
		rl = (int)(l1 + fill_len + 4);
		{
			char resp[1024];
			int n = http_request(port, req, (size_t)rl, resp, sizeof(resp));
			CHECK(n > 0 && strstr(resp, "HTTP/1.1 200 OK\r\n") != NULL && body_equals(resp, n, "ok", 2), "exact 4096-byte header accepted");
		}
	}
	CHECK(g_ok_hits == 1, "bad requests never reach handler; only exact-limit request does");
	(void)i;

	srv_stop(&ctx, &th);
	hs_destroy(hs);
}

/* ---- 5. 接管（takeover + pending） ---- */
static intptr_t g_take_fd = -1;
static int g_take_resp_after = 0;
static int g_take_send_after = 0;
static int g_take_again = 0;
static size_t g_take_pending_len = 0;
static unsigned char g_take_pending[4096];

static void on_takeover(hs_conn_t *c, const hs_request_t *req, void *user)
{
	const void *pending = NULL;
	size_t pending_len = 0;
	intptr_t fd;
	static const char resp[] = "HTTP/1.1 101 Switching Protocols\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
	(void)user;
	(void)req;

	fd = hs_takeover(c, &pending, &pending_len);
	g_take_fd = fd;
	g_take_pending_len = pending_len;
	if (pending_len > 0 && pending != NULL)
	{
		size_t copy_len = pending_len > sizeof(g_take_pending) ? sizeof(g_take_pending) : pending_len;
		memcpy(g_take_pending, pending, copy_len);
	}
	g_take_resp_after = hs_respond(c, 200, "text/plain", "x", 1);
	g_take_send_after = hs_send(c, "x", 1);
	g_take_again = (int)(hs_takeover(c, NULL, NULL) == (intptr_t)-1 ? -1 : 0);
	if (fd >= 0)
	{
		(void)test_send_all(fd, resp, strlen(resp));
		TEST_CLOSE(fd);
	}
}

static void test_takeover(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread th;
	char resp[2048];
	char req[4096];
	int port;
	int n;
	int extra_len = 3000;
	const char *head = "GET /take HTTP/1.1\r\nHost: t\r\n\r\n";
	size_t head_len = strlen(head);

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(takeover)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(port > 0, "takeover server port");
	CHECK(hs_add_handler(hs, "GET", "/take", on_takeover, NULL) == 0, "add /take");
	srv_start(&ctx, &th, hs);

	memcpy(req, head, head_len);
	memset(req + head_len, 'Z', (size_t)extra_len);
	n = http_request(port, req, head_len + (size_t)extra_len, resp, sizeof(resp));
	CHECK(n > 0 && strstr(resp, "HTTP/1.1 101 Switching Protocols\r\n") != NULL, "takeover sends raw 101");
	CHECK(g_take_fd >= 0, "takeover returns valid fd");
	CHECK(g_take_resp_after == -1, "hs_respond after takeover fails");
	CHECK(g_take_send_after == -1, "hs_send after takeover fails");
	CHECK(g_take_again == -1, "second takeover fails");
	CHECK(g_take_pending_len == (size_t)extra_len, "pending captures pre-read extra bytes");
	CHECK(g_take_pending_len <= sizeof(g_take_pending) && memcmp(g_take_pending, req + head_len, (size_t)extra_len) == 0, "pending bytes match extra payload");

	srv_stop(&ctx, &th);
	hs_destroy(hs);
}

/* ---- 6. exitflag 轮询退出 ---- */
static void test_exitflag(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread th;

	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(exitflag)");
	if (!hs)
	{
		return;
	}
	/* 预置 exitflag：若在 hs_run 进入前已置 1，应立即返回 */
	ctx.hs = hs;
	ctx.exitflag = 1;
	thread_create(&th, srv_thread, &ctx);
	thread_join(th, 0);
	CHECK(1, "pre-set exitflag returns immediately");

	/* 运行中置 exitflag：靠 100ms poll 超时退出（不额外发连接唤醒） */
	ctx.hs = hs;
	ctx.exitflag = 0;
	thread_create(&th, srv_thread, &ctx);
	thread_sleep(150);
	srv_stop(&ctx, &th);
	CHECK(1, "exitflag set during poll wait returns");
	hs_destroy(hs);
}

/* ---- 7. spawn 并发任务 ---- */
static volatile int g_spawn_slow_entered = 0;
static volatile int g_spawn_slow_release = 0;

static void on_spawn_slow(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)req;
	(void)user;
	g_spawn_slow_entered = 1;
	while (!g_spawn_slow_release)
	{
		thread_sleep(5);
	}
	hs_respond(c, 200, "text/plain", "slow", 4);
}

static void on_spawn_fast(hs_conn_t *c, const hs_request_t *req, void *user)
{
	(void)req;
	(void)user;
	hs_respond(c, 200, "text/plain", "fast", 4);
}

static void test_spawn_concurrency(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread srv_th;
	Thread slow_th;
	Thread fast_th;
	test_client_ctx_t slowc;
	test_client_ctx_t fastc;
	int port;
	int i;
	int fast_joined = 0;
	int slow_joined = 0;

	spawn_reset();
	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(spawn concurrency)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(hs_add_handler(hs, "GET", "/slow", on_spawn_slow, NULL) == 0, "add /slow");
	CHECK(hs_add_handler(hs, "GET", "/fast", on_spawn_fast, NULL) == 0, "add /fast");
	hs_set_spawn(hs, test_spawn, NULL);
	g_spawn_slow_entered = 0;
	g_spawn_slow_release = 0;
	memset(&slowc, 0, sizeof(slowc));
	slowc.port = port;
	slowc.request = "GET /slow HTTP/1.1\r\nHost: t\r\n\r\n";
	memset(&fastc, 0, sizeof(fastc));
	fastc.port = port;
	fastc.request = "GET /fast HTTP/1.1\r\nHost: t\r\n\r\n";
	srv_start(&ctx, &srv_th, hs);
	thread_create(&slow_th, test_client_thread, &slowc);
	for (i = 0; i < 300 && !g_spawn_slow_entered; i++)
	{
		thread_sleep(10);
	}
	CHECK(g_spawn_slow_entered, "slow handler entered");
	thread_create(&fast_th, test_client_thread, &fastc);
	for (i = 0; i < 300 && !fastc.done; i++)
	{
		thread_sleep(10);
	}
	CHECK(fastc.done, "fast request completes while slow handler blocked");
	if (fastc.done)
	{
		thread_join(fast_th, 0);
		fast_joined = 1;
		CHECK(fastc.rc > 0 && strstr(fastc.resp, " 200 ") != NULL, "fast status 200");
		CHECK(body_equals(fastc.resp, fastc.rc, "fast", 4), "fast body");
	}
	g_spawn_slow_release = 1;
	for (i = 0; i < 300 && !slowc.done; i++)
	{
		thread_sleep(10);
	}
	CHECK(slowc.done, "slow request completes after release");
	if (slowc.done)
	{
		thread_join(slow_th, 0);
		slow_joined = 1;
		CHECK(slowc.rc > 0 && strstr(slowc.resp, " 200 ") != NULL, "slow status 200");
		CHECK(body_equals(slowc.resp, slowc.rc, "slow", 4), "slow body");
	}
	if (!fast_joined)
	{
		thread_join(fast_th, 0);
		CHECK(fastc.rc > 0 && strstr(fastc.resp, " 200 ") != NULL, "fast late status 200");
	}
	if (!slow_joined)
	{
		thread_join(slow_th, 0);
		CHECK(slowc.rc > 0 && strstr(slowc.resp, " 200 ") != NULL, "slow late status 200");
	}
	srv_stop(&ctx, &srv_th);
	spawn_reset();
	hs_destroy(hs);
}

static void test_spawn_fail(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread srv_th;
	char resp[1024];
	int port;
	int rc;

	spawn_reset();
	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(spawn fail)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(hs_add_handler(hs, "GET", "/fast", on_spawn_fast, NULL) == 0, "add /fast(fail)");
	hs_set_spawn(hs, test_spawn, NULL);
	mutex_lock(&g_spawn_mtx);
	g_spawn_fail_next = 1;
	mutex_unlock(&g_spawn_mtx);
	srv_start(&ctx, &srv_th, hs);
	rc = http_get(port, "/fast", resp, sizeof(resp));
	CHECK(rc <= 0, "spawn failure closes connection without response");
	rc = http_get(port, "/fast", resp, sizeof(resp));
	CHECK(rc > 0 && strstr(resp, " 200 ") != NULL, "request after spawn failure works");
	srv_stop(&ctx, &srv_th);
	spawn_reset();
	hs_destroy(hs);
}

static void test_spawn_drain(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread srv_th;
	Thread cli_th;
	test_client_ctx_t cli;
	int port;
	int i;

	spawn_reset();
	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(spawn drain)");
	if (!hs)
	{
		return;
	}
	port = hs_port(hs);
	CHECK(hs_add_handler(hs, "GET", "/slow", on_spawn_slow, NULL) == 0, "add /slow(drain)");
	hs_set_spawn(hs, test_spawn, NULL);
	g_spawn_slow_entered = 0;
	g_spawn_slow_release = 0;
	memset(&cli, 0, sizeof(cli));
	cli.port = port;
	cli.request = "GET /slow HTTP/1.1\r\nHost: t\r\n\r\n";
	srv_start(&ctx, &srv_th, hs);
	thread_create(&cli_th, test_client_thread, &cli);
	for (i = 0; i < 300 && !g_spawn_slow_entered; i++)
	{
		thread_sleep(10);
	}
	CHECK(g_spawn_slow_entered, "drain slow handler entered");
	ctx.exitflag = 1;
	thread_sleep(250);
	CHECK(ctx.done == 0, "hs_run waits active connections after exitflag");
	g_spawn_slow_release = 1;
	for (i = 0; i < 300 && !cli.done; i++)
	{
		thread_sleep(10);
	}
	CHECK(cli.done, "drain client completed");
	if (cli.done)
	{
		thread_join(cli_th, 0);
		CHECK(cli.rc > 0 && strstr(cli.resp, " 200 ") != NULL, "drain response 200");
		CHECK(body_equals(cli.resp, cli.rc, "slow", 4), "drain response body");
	}
	else
	{
		thread_join(cli_th, 0);
	}
	thread_join(srv_th, 0);
	CHECK(ctx.done == 1, "hs_run returned after active connection done");
	spawn_reset();
	hs_destroy(hs);
}

static void test_spawn_cap(void)
{
	hs_server_t *hs;
	srv_ctx_t ctx;
	Thread srv_th;
	intptr_t clients[65];
	int connected = 0;
	int i;
	int n = 0;
	int calls = 0;
	hs_task_fn fns[64];
	void *args[64];
	int port;

	spawn_reset();
	mutex_lock(&g_spawn_mtx);
	g_spawn_queue_mode = 1;
	mutex_unlock(&g_spawn_mtx);
	hs = hs_create("127.0.0.1", 0);
	CHECK(hs != NULL, "hs_create(spawn cap)");
	if (!hs)
	{
		spawn_reset();
		return;
	}
	port = hs_port(hs);
	hs_set_spawn(hs, test_spawn, NULL);
	srv_start(&ctx, &srv_th, hs);
	for (i = 0; i < 65; i++)
	{
		clients[i] = test_connect_raw(port);
		if (clients[i] < 0)
		{
			CHECK(0, "raw connect for cap test");
			break;
		}
		connected++;
	}
	for (i = 0; i < 300; i++)
	{
		mutex_lock(&g_spawn_mtx);
		n = g_spawn_queue_n;
		calls = g_spawn_calls;
		mutex_unlock(&g_spawn_mtx);
		if (calls >= 64 && n >= 64)
		{
			break;
		}
		thread_sleep(10);
	}
	if (connected == 65)
	{
		CHECK(test_wait_peer_closed(clients[64], 2000), "65th connection closed by cap");
	}
	mutex_lock(&g_spawn_mtx);
	n = g_spawn_queue_n;
	calls = g_spawn_calls;
	mutex_unlock(&g_spawn_mtx);
	CHECK(connected == 65, "65 raw clients connected");
	CHECK(calls == 64, "spawn called exactly 64 times (cap)");
	CHECK(n == 64, "64 connection tasks queued");
	ctx.exitflag = 1;
	for (i = 0; i < connected; i++)
	{
		TEST_CLOSE(clients[i]);
	}
	mutex_lock(&g_spawn_mtx);
	n = g_spawn_queue_n;
	if (n > 64)
	{
		n = 64;
	}
	for (i = 0; i < n; i++)
	{
		fns[i] = g_spawn_queue_fn[i];
		args[i] = g_spawn_queue_arg[i];
	}
	mutex_unlock(&g_spawn_mtx);
	for (i = 0; i < n; i++)
	{
		fns[i](args[i]);
	}
	thread_join(srv_th, 0);
	CHECK(ctx.done == 1, "hs_run drained queued tasks");
	spawn_reset();
	hs_destroy(hs);
}

int main(void)
{
#if defined(_WIN32) || defined(_WIN64)
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
	{
		printf("HTTPSERVER-FAILED (WSAStartup)\n");
		return 1;
	}
#endif
	setvbuf(stdout, NULL, _IONBF, 0);
	mutex_create(&g_spawn_mtx);
	printf("httpserver_test: create/limits\n");
	test_create_and_limits();
	printf("httpserver_test: routes/responses\n");
	test_routes_and_responses();
	printf("httpserver_test: middleware\n");
	test_middleware();
	printf("httpserver_test: bad requests\n");
	test_bad_requests();
	printf("httpserver_test: takeover\n");
	test_takeover();
	printf("httpserver_test: exitflag\n");
	test_exitflag();
	printf("httpserver_test: spawn concurrency\n");
	test_spawn_concurrency();
	printf("httpserver_test: spawn fail\n");
	test_spawn_fail();
	printf("httpserver_test: spawn drain\n");
	test_spawn_drain();
	printf("httpserver_test: spawn cap\n");
	test_spawn_cap();
	mutex_destroy(&g_spawn_mtx);

#if defined(_WIN32) || defined(_WIN64)
	WSACleanup();
#endif
	if (g_failures == 0)
	{
		printf("HTTPSERVER-OK\n");
		return 0;
	}
	printf("HTTPSERVER-FAILED (%d)\n", g_failures);
	return 1;
}
