/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : httpserver.h
 * @brief : 极简 HTTP/1.1 接入服务器（单请求/连接；支持动态请求缓冲、chunked 请求体与 chunked 流式响应）。
 *          设计约束：不依赖 cogo、不创建线程（零 pthread / CreateThread），只用 libc + 平台 socket。
 *          默认写法是阻塞串行：hs_run() 里 accept → 读请求 → 中间件 → 路由 handler → 响应 → close。
 *          可用 hs_set_spawn() 注册连接任务调度器（如 cogo_go 适配器）：accept 后把连接交给独立任务执行，
 *          hs_run() 继续 accept；未注册时保持默认串行行为。
 *          内部 accept 使用短超时轮询（poll（POSIX）/ WSAPoll（Windows）+ 非阻塞 accept），每轮检查 *exitflag；
 *          装上 cogo netio hook（cogo_hook_install(COGO_HOOK_TARGET_NET)，须在 hs_create 之前安装）并在协程里调 hs_run() 时，
 *          等待/收发被 hook 挂起（park）到 reactor，不占 OS 线程 → 同一份代码即协程异步。
 * @author : codeofcc
 * @email :
 * @version : 1.6.0
 * @date : 2026/12/21
 * @note 修改记录:
 * - 初始化版本 2026.12.21（从 mediaserver/c server_http.c 抽出的通用接入层）
 * - 2026.12.21 增加 hs_set_spawn 连接任务调度钩子（默认串行不变）
 * - 2026.12.21 请求/body/pending 改为 cbase array 动态扩容（去掉 4096 上限）；支持 chunked 请求体；
 *   新增 hs_send_head_chunked + hs_send_end 流式响应（SSE）；去掉路由 64 / 中间件 16 固定条数上限
 * - 2026.12.21 增加 hs_static 静态文件映射（GET/HEAD、MIME、目录 index.html、路径穿越防护）
 * - 2026.12.21 hs_add_handler 重命名为 hs_handle（handler 是路由覆盖注册，避免 add/remove 歧义）
 * - 2026.12.21 静态文件注册函数命名统一为 hs_static（去掉 add_ 前缀）
 * - 2026.12.21 增加 hs_static_asset 嵌入目录包映射（单文件 CBASE_ASSET_DIR 1，CMake 打包脚本记录在接口注释；低于 C23 不声明）
 * - 2026.12.21 hs_static_asset 实现无条件编译（声明仍仅在 C23/#embed 暴露；允许 C23 消费方链接按 C11 构建的 libcbase.a）
 *
 * 协议与处理契约：
 * - 单请求语义：每连接只解析一个请求，处理完 handler 后 close（响应头一般带 Connection: close；
 *   chunked 流式响应带 Connection: keep-alive 供 SSE 等长连接期间持续发送，handler 返回后连接仍会关闭）；
 *   不支持 keep-alive 多请求 / pipeline。请求行只接受 METHOD SP /target SP HTTP/1.1（origin-form，target 必须以 '/' 开头）。
 * - 请求体无固定字节上限（动态数组按需增长，只受内存限制）：请求头（含结尾 \r\n\r\n）与 body 均可超过
 *   4096 字节。请求头可带 Content-Length，或 Transfer-Encoding: chunked（大小写不敏感，仅支持单个
 *   chunked 值；chunk 数据解码后连续存入 req->body，chunk 扩展与 trailer 忽略；同时出现 Content-Length
 *   与 Transfer-Encoding、或其它 Transfer-Encoding 值均视为 400）。不支持 Expect: 100-continue。
 *   畸形请求行/头、非法或重复 Content-Length、畸形 chunked 等解析失败：库自动回 400 Bad Request
 *   （Content-Type: text/plain，body 为 "bad request\n"）并 close，不调用中间件和 handler。
 *   req->raw 是请求头 +（解码后的）body 的连续字节（chunked 时不含 chunk 帧与 trailer），
 *   raw[head_len + body_len] 为 NUL；req->head_len 为请求头字节数。
 * - 连接流程：accept → 读取/解析请求 → 中间件链（按注册顺序）→ 路由 handler → close。
 *   路由按方法分 map：9 个常用方法（GET/HEAD/POST/PUT/DELETE/CONNECT/OPTIONS/TRACE/PATCH）用固定数组槽，
 *   其它方法（如 WebDAV 的 PROPFIND/MKCOL、自定义方法等）按 method 名动态放入扩展 map；method 为 NULL
 *   或 "*" 表示任意方法，单独存入任意方法 map。查找先查请求方法自己的 map（常用数组或扩展 map），未命中
 *   再查任意方法 map；同一方法 map 内先按完整 path 精确查，未命中再扫末尾单独 '*' 的
 *   前缀键（多个前缀命中取最长前缀）。路由都不命中：库自动回 404 Not Found（Content-Type: text/plain，
 *   body 为 "not found\n"）后 close。
 *   中间件返回非 0 拦截：不再调用后续中间件和 handler，随后 close；中间件应在返回前自行 hs_respond，
 *   否则客户端收到空连接关闭。handler 返回后库 close（成功 hs_takeover 除外）。
 * - 默认单线程串行：未调用 hs_set_spawn() 时 hs_run() 同一时刻只处理一个连接，处理完才 accept 下一个；
 *   不提供线程安全保证。请求读取与 handler 执行期间不检查 exitflag；无读超时，慢客户端会阻塞后续连接。
 * - 连接任务并发模式：调用 hs_set_spawn() 后，每个 accept 的连接交给 spawn 调度为独立任务，任务内流程
 *   不变（读取解析→中间件→handler→响应/close）。hs_run() 只负责 accept，因此某连接在读取、中间件或
 *   handler 中等待时不会挡住 accept 和其他连接。每个连接拥有独立 hs_conn_t；不同连接的回调可在阻塞点
 *   交错执行，宿主调度器有多个工作线程时可能真正并行，handler/中间件/user 共享数据须调用方自行同步。
 *   请求处理期间不检查 exitflag、不打断活跃连接；无读超时，慢客户端占用一个连接任务直到完成/断开；
 *   库不限制同时活跃连接数，宿主可在 spawn 回调返回非 0 施加背压（库 close 该连接）。
 *   纯 CPU 长计算仍会占住宿主工作线程。
 * - 注册表：路由/中间件必须在 hs_run() 之前注册完（运行中只读、无锁；运行中再注册属未定义行为）。
 *   路由/中间件数量无固定上限（map/array 动态扩容，只受内存限制）；method/path 在注册时由库拷贝保存
 *   （调用方字符串可释放）；路由按方法分 map：9 个常用方法用固定数组槽，其它方法名动态进扩展 map，
 *   NULL/"*" 单独进任意方法 map；同一方法 map 内重复注册同一 path 由 map 覆盖（后注册生效）。
 *   内存不足返回 -1。
 * - 静态文件：hs_static(hs, url_path, file_dir) 注册 GET/HEAD 的 URL 前缀 → 本地目录映射
 *   （自动注册精确路径与末尾 '*' 前缀路由；相对路径 %XX 解码、拒绝 '..'/反斜杠/冒号/NUL、目录补 index.html）；
 *   详见函数注释。静态映射与路由一样须在 hs_run() 前注册，上下文由 hs_destroy() 释放。
 * - 嵌入资源：hs_static_asset(hs, url_path, bundle, bundle_size) 用单个目录包提供与 hs_static 相同的
 *   URL/路径/MIME/GET/HEAD 语义，不读本地文件；调用方用 C23 #embed 在编译期把目录包文件嵌入。
 *   该函数仅在 C23 且编译器支持 __has_embed 时声明，低于 C23 的编译器不声明；库实现不依赖 #embed，
 *   始终编译进 libcbase.a 并导出符号，供按 C23 编译的消费方链接按 C11 构建的库。
 * - 响应：一次性 hs_respond / hs_respond_json；定长分段 hs_send_head + 0..N 次 hs_send；
 *   chunked 流式 hs_send_head_chunked + 0..N 次 hs_send（每次一个 chunk）+ hs_send_end 收尾（SSE 等）。
 *   三种响应方式互斥；成功调用 hs_takeover 后不能再发任何库响应。
 * - 内存/合法性：除明确注明可为 NULL 的参数外，句柄/指针参数不得为 NULL，未设防（传 NULL 会崩溃）。
 *   hs_request_t 内的字符串指针归库所有，只在当前中间件/handler 调用期间有效；需要保存请自行拷贝。
 * - 平台：Linux/macOS（POSIX socket）/ Windows（winsock2；hs_create 内自动 WSAStartup、hs_destroy 里
 *   WSACleanup；MSVC 链接 ws2_32.lib，CMake 在 WIN32 下 target_link_libraries(cbase PUBLIC ws2_32)）。
 *   hs_create 按 bind_ip 绑定 IPv4 地址（NULL/""/"0.0.0.0" 表示 INADDR_ANY），POSIX 下启用
 *   SO_REUSEADDR，listen backlog 64；port 传 0 时由系统分配空闲端口，可用 hs_port() 查询实际端口。
 */
#ifndef HTTPSERVER_H
#define HTTPSERVER_H

#include <stddef.h>
#include <stdint.h>
#include <signal.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief 服务器句柄（不透明）
typedef struct hs_server hs_server_t;
/// @brief 单个连接句柄（不透明；每连接独立，只在当前中间件/handler 调用期间有效）
typedef struct hs_conn hs_conn_t;

/// @brief 已解析的请求；内存归库所有，中间件/handler 返回后失效
typedef struct hs_request
{
	const char *method; ///< 请求方法原文（如 "GET" / "POST"；不转大写）
	const char *path;   ///< 路径部分（不含 "?query"，以 '/' 开头；不做 URL 解码）
	const char *query;  ///< '?' 之后原文；无 query 为空串 ""；不做 URL 解码
	const char *body;   ///< 请求体（NUL 结尾，可为空串；可含内嵌 NUL，长度以 body_len 为准；chunked 已解码）
	size_t body_len;    ///< 请求体字节数（Content-Length 长度，或 chunked 解码后长度；无则 0）
	const char *raw;    ///< 请求字节（请求行起，头+body；chunked 时为头+解码后 body；NUL 结尾于 raw[head_len + body_len]）
	size_t head_len;    ///< 头部字节数（含结尾 \r\n\r\n）
} hs_request_t;
/* 说明：method/path/query/body/raw 都是 NUL 结尾字符串（body 可含内嵌 NUL），指针生命周期仅限当前回调。
 * raw 头止于 head_len，WebSocket 握手用 raw[0..head_len)（先自行拷走）。 */

/**
 * @brief 中间件回调：按注册顺序、在路由 handler 之前逐个调用（仅解析成功的请求）
 * @param c 连接句柄
 * @param req 已解析请求（只在本次调用期间有效）
 * @param user hs_add_midware 注册时传入的用户指针（可为 NULL）
 * @return 0=放行继续；非 0=拦截（不再调后续中间件和 handler；须在返回前自行 hs_respond，
 *         否则该连接无响应直接 close）
 */
typedef int (*hs_midware_fn)(hs_conn_t *c, const hs_request_t *req, void *user);

/**
 * @brief 路由处理器：method+path 命中后调用
 * @param c 连接句柄
 * @param req 已解析请求（只在本次调用期间有效）
 * @param user hs_handle 注册时传入的用户指针（可为 NULL）
 * @note 返回后库 close 连接（handler 内 hs_takeover 成功则库不再 close/读写）。
 *       未发任何响应就返回则客户端收到空连接关闭；不要保存 req 内指针。
 */
typedef void (*hs_handler_fn)(hs_conn_t *c, const hs_request_t *req, void *user);

/**
 * @brief 连接任务入口（库内部使用；宿主只负责调度调用，不解释 arg）
 * @param arg 连接任务参数（库分配；宿主只应原样传给 fn(arg)）
 */
typedef void (*hs_task_fn)(void *arg);

/**
 * @brief 连接任务调度回调：把连接任务交给宿主执行环境（如 cogo_go 协程）
 * @param fn 任务入口（不得为 NULL）
 * @param arg 任务参数（库分配；宿主只应把原值传给 fn(arg)，不得解引用或另作他用；fn 返回后由库回收）
 * @param user hs_set_spawn() 注册时传入的用户指针（可为 NULL）
 * @return 0=调度成功：宿主保证之后恰好调用一次 fn(arg)；非 0=调度失败：库立即关闭该连接并回收任务，
 *         不调用 fn
 * @note 在 hs_run() 的 accept 路径（hs_run 所在线程）中调用；应只做调度并尽快返回，不得阻塞。
 *       成功必须保证恰好调用一次 fn(arg)；失败时不得调用 fn。fn(arg) 返回即该连接任务结束（库回收任务）。
 *       任务可在同一线程的后续调度点执行，也可由宿主的其他调度线程执行（执行环境由宿主保证）。
 */
typedef int (*hs_spawn_fn)(hs_task_fn fn, void *arg, void *user);

/**
 * @brief 创建并监听 HTTP 服务器（内部 socket+bind+listen）
 * @param bind_ip 绑定的 IPv4 地址字符串（点分十进制，如 "127.0.0.1" / "192.168.0.10"）；
 *                NULL、"" 或 "0.0.0.0" 表示绑定 INADDR_ANY；非法 IPv4 字符串返回 NULL
 * @param port 监听端口 1..65535；0 表示由系统分配一个空闲端口（可用 hs_port() 查询实际端口）；
 *             <0 或 >65535 返回 NULL
 * @return 成功返回服务器句柄；IPv4 非法、socket/bind/listen/getsockname 失败或 port 非法返回 NULL
 * @note 仅支持 IPv4；POSIX 下启用 SO_REUSEADDR、backlog 64；Windows 自动 WSAStartup（失败返回 NULL）。
 *       bind_ip 只在调用期间使用，返回后调用方可释放/修改原字符串。非线程安全。
 */
hs_server_t *hs_create(const char *bind_ip, int port);

/**
 * @brief 获取服务器实际监听端口
 * @param hs 服务器句柄（不得为 NULL，未设防）
 * @return 实际监听端口（1..65535）
 * @note hs_create 传 0 时返回系统分配的空闲端口；显式端口时返回同一端口。创建后端口不再变化，
 *       只能在 hs_create() 成功后、hs_destroy() 之前调用。
 */
int hs_port(const hs_server_t *hs);

/**
 * @brief 关闭监听并释放服务器全部内部资源
 * @note 只能在 hs_run() 返回后调用（或从未调用 hs_run() 时）；不得与 hs_run() 并发调用。
 *       设置 hs_set_spawn() 时，hs_run() 返回前已等待全部活跃连接任务结束。
 *       hs 不得为 NULL（未设防）。
 */
void hs_destroy(hs_server_t *hs);

/**
 * @brief 注册路由
 * @param hs 服务器句柄
 * @param method HTTP 方法（按原文区分大小写比较；支持任意 method 名：9 个常用方法走固定数组，其它走扩展 map）；
 *               NULL 或 "*" 表示任意方法（单独存入任意方法 map）
 * @param path 路径；须非空且以 '/' 开头。全等匹配；末尾单独 '*' 表示前缀匹配：去掉末尾一个 '*'
 *             后，请求 path 以该前缀开头即命中（'*' 匹配任意字符含空串，如 "/api/" 末尾加 '*'
 *             可匹配 "/api/" 开头任意路径，包括 "/api/" 本身）
 * @param fn 处理函数（不得为 NULL，未设防）
 * @param user 透传给处理函数的用户指针（可为 NULL）
 * @return 0 成功（内存不足返回 -1；路由数量无固定上限，返回 -1 只在 map 分配/扩容失败时）
 * @note 每个方法一个 map：9 个常用方法（GET/POST/HEAD/PUT/DELETE/PATCH/OPTIONS/TRACE/CONNECT）用固定数组槽，
 *       其它 method 名动态建扩展 map；NULL/"*" 进任意方法 map。map 的 key=path 原文，value=handler；
 *       同一 method+path 重复注册由 map 覆盖，后注册生效。请求查找：先请求方法自己的 map（常用数组或扩展
 *       map），未命中再任意方法 map；同一方法内精确 path 优先于前缀匹配，多个前缀命中取最长前缀。
 *       method/path 注册时由库拷贝保存，调用方可立即释放原字符串。
 *       须在 hs_run() 之前调用；hs/path/fn 不得为 NULL（未设防，不做参数检查）。
 */
int hs_handle(hs_server_t *hs, const char *method, const char *path, hs_handler_fn fn, void *user);

/**
 * @brief 追加中间件（先注册先执行，解析成功的每个请求都过）
 * @param hs 服务器句柄
 * @param fn 中间件回调（不得为 NULL，未设防）
 * @param user 透传给中间件的用户指针（可为 NULL）
 * @return 0 成功（内存不足返回 -1；中间件数量无固定上限，返回 -1 只在 array 扩容失败时）
 * @note 须在 hs_run() 之前调用；运行中只读无锁，运行中再注册属未定义行为。
 */
int hs_add_midware(hs_server_t *hs, hs_midware_fn fn, void *user);

/**
 * @brief 注册静态文件映射：把 url_path 前缀下的 GET/HEAD 请求映射到 file_dir 中的文件
 * @param hs 服务器句柄
 * @param url_path URL 路径前缀（须非空且以 '/' 开头，如 "/" 或 "/assets"；末尾 '/' 会被忽略；
 *                 "/assets" 匹配 "/assets"、"/assets/" 及 "/assets/..."，不匹配 "/assetsx"）
 * @param file_dir 本地文件根目录（须非空；不做 realpath/符号链接越界校验）
 * @return 0 成功（内存不足返回 -1）
 * @note 内部注册 GET/HEAD 的精确 path + 末尾 '*' 前缀路由，须在 hs_run() 之前调用；同一路径重复注册
 *       由 map 覆盖（后注册生效）。请求相对前缀的路径先做 %XX 解码；拒绝 NUL、反斜杠、':'、解码后以 '/'
 *       开头的绝对路径、任何以 ".." 开头的路径段（含 Windows 尾随空格/点的变体）和非法 % 转义。
 *       相对路径为空或以 '/' 结尾时补 index.html；不提供目录列表/自动重定向。
 *       返回 400（非法 % 转义）、403（路径穿越/禁止字符）、404（文件不存在/非普通文件/直接请求目录且未以 '/' 结尾）、
 *       500（内存不足）；Content-Type 按扩展名映射（文本类带 charset=utf-8），未知类型 application/octet-stream；
 *       GET 用 hs_send_head + hs_send 流式发送，HEAD 只发响应头（Content-Length 为文件大小）。
 *       url_path/file_dir 不得为 NULL（未设防）；字符串注册时由库拷贝保存，调用方可立即释放。
 */
int hs_static(hs_server_t *hs, const char *url_path, const char *file_dir);

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 202311L && defined(__has_embed)
/*
 * 目录包格式（CBASE_ASSET_DIR 1，路径/文件内容均按原始字节处理）：
 *   CBASE_ASSET_DIR 1\n
 *   <path_len> <file_size> <path>\n
 *   ...（按相对路径字典序，0..N 行）
 *   \n
 *   <按上面顺序直接拼接的文件原始字节>
 *
 * - <path_len> 是 <path> 的字节数；<path> 使用相对路径、“/” 分隔，不含前导 “/”、反斜杠、冒号、NUL 或 “..” 段。
 * - 第一个空行结束文本索引，之后依次是每个文件的原始字节（无压缩、无对齐填充、无 NUL 结尾）。
 * - 目录包由下面的 CMake 脚本生成；文件内容不进 C 源码，C 端只写一次 #embed。
 */
// CMake 目录打包脚本（保存为 embed_assets.cmake；用法：
//   cmake -DROOT=<web目录> -DOUT=<输出.cpack> -P embed_assets.cmake）：
//
//   if(NOT DEFINED ROOT OR NOT DEFINED OUT)
//       message(FATAL_ERROR "ROOT and OUT required")
//   endif()
//   file(GLOB_RECURSE _files "${ROOT}/*")
//   list(SORT _files)
//   set(_meta "CBASE_ASSET_DIR 1\n")
//   set(_data_files "")
//   foreach(_f IN LISTS _files)
//       if(IS_DIRECTORY "${_f}")
//           continue()
//       endif()
//       file(RELATIVE_PATH _rel "${ROOT}" "${_f}")
//       file(TO_CMAKE_PATH "${_rel}" _rel)
//       file(SIZE "${_f}" _size)
//       string(LENGTH "${_rel}" _plen)
//       string(APPEND _meta "${_plen} ${_size} ${_rel}\n")
//       list(APPEND _data_files "${_f}")
//   endforeach()
//   string(APPEND _meta "\n")
//   file(WRITE "${OUT}" "${_meta}")
//   foreach(_f IN LISTS _data_files)
//       file(READ "${_f}" _data)
//       file(APPEND "${OUT}" "${_data}")
//   endforeach()
//
// 调用示例：
//   static const unsigned char web_bundle[] = { #embed "web.cpack" };
//   hs_static_asset(hs, "/", web_bundle, sizeof(web_bundle));
/**
 * @brief 注册嵌入目录包映射：把 url_path 前缀下的 GET/HEAD 请求映射到目录包内的文件
 * @param hs 服务器句柄
 * @param url_path URL 路径前缀（须非空且以 '/' 开头，如 "/" 或 "/assets"；末尾 '/' 会被忽略；
 *                 "/assets" 匹配 "/assets"、"/assets/" 及 "/assets/..."，不匹配 "/assetsx"）
 * @param bundle 目录包字节指针（由 C23 #embed 嵌入的 .cpack 文件；不得为 NULL；库不拷贝）
 * @param bundle_size 目录包字节数（通常为 sizeof(bundle)）
 * @return 0 成功（内存不足、目录包格式非法或内部路由注册失败返回 -1）
 * @note 仅在 C23 且编译器支持 __has_embed 时声明（#embed 可用）；低于 C23 或不支持 #embed 的环境不提供声明。
 *       实现本身不使用 #embed，库内无条件编译并导出该符号，以便按 C23 编译的消费方链接受 C11 构建的 libcbase.a。
 *       目录包格式和 CMake 生成脚本见上方注释。注册时解析目录包文本索引并建立 {path,data,size} 数组；
 *       bundle 必须存活到 hs_destroy() 返回（通常为 static const 数组，由 #embed 生成）；url_path 由库拷贝。
 *       请求阶段只查内存索引、直接 hs_send 发送数据切片，不做文件 I/O、不解压。
 *       内部注册 GET/HEAD 的精确 path + 末尾 '*' 前缀路由，须在 hs_run() 之前调用；同一路径重复注册
 *       由 map 覆盖（后注册生效）。请求相对前缀的路径先做 %XX 解码；拒绝 NUL、反斜杠、':'、解码后以 '/'
 *       开头的绝对路径、任何以 ".." 开头的路径段（含 Windows 尾随空格/点的变体）和非法 % 转义。
 *       相对路径为空或以 '/' 结尾时补 index.html；不提供目录列表/自动重定向。目录包内路径精确匹配；
 *       返回 400（非法 % 转义）、403（路径穿越/禁止字符）、404（未命中）、500（内存不足）；
 *       Content-Type 按扩展名映射（文本类带 charset=utf-8），未知类型 application/octet-stream；
 *       GET 用 hs_send_head + hs_send 发送，HEAD 只发响应头（Content-Length 为资源字节数）；
 *       索引只读，可在 hs_set_spawn() 并发模式下使用。
 */
int hs_static_asset(hs_server_t *hs, const char *url_path,
                    const void *bundle, size_t bundle_size);
#endif

/**
 * @brief 设置连接任务调度器：每个 accept 的连接交给独立任务执行（如 cogo 协程并发处理）
 * @param hs 服务器句柄
 * @param spawn 任务调度回调（不得为 NULL，未设防；如用 cogo_go 封装的适配器）
 * @param user 透传给 spawn 的用户指针（可为 NULL）
 * @note 须在 hs_run() 之前调用；未调用时 hs_run() 保持单连接串行阻塞行为。多次调用以最后一次为准。
 *       spawn 返回 0 后，该连接在 fn(arg) 任务中执行完整流程，hs_run() 继续 accept 下一个连接。
 *       库不限制同时活跃连接数；宿主可在 spawn 回调返回非 0 对新连接施加背压（库立即 close 该连接）；
 *       连接任务分配失败同样直接 close。exitflag 置位后 hs_run() 停止 accept，等待所有活跃连接任务结束
 *       （fn 返回）后才返回，期间不再接新连接。
 *       每个连接拥有独立 hs_conn_t；多连接回调可交错/并行执行，handler/中间件/user 共享数据须调用方同步；
 *       路由/中间件表仍须在 hs_run() 前注册完且运行中只读。cbase 自身不创建线程，执行环境由宿主提供。
 */
void hs_set_spawn(hs_server_t *hs, hs_spawn_fn spawn, void *user);

/**
 * @brief 阻塞运行 accept 循环（默认单连接串行；设置 hs_set_spawn() 后每连接独立任务并发处理）
 * @param hs 服务器句柄
 * @param exitflag 退出标志指针：*exitflag != 0 时退出；可传 NULL = 永不退出。
 *        必须指向 volatile sig_atomic_t（可从信号处理器/其他线程/协程置位；信号处理器只能写此类型）
 * @note 内部用 poll（POSIX）/ WSAPoll（Windows）+ 非阻塞 accept，等待超时约 100ms，每轮检查 *exitflag；
 *       默认串行模式退出延迟 ≤ 约 100ms + 当前请求处理时间（处理请求期间不打断）；设置 hs_set_spawn() 后
 *       退出延迟 ≤ 约 100ms + 等待所有活跃连接任务结束（所有 fn 返回后返回）。
 *       瞬时 accept 错误（EINTR/ECONNABORTED/EAGAIN 等）继续循环；其他错误同样停止 accept，等待活跃连接
 *       任务结束（如有）后返回。
 *       cogo：须在 hs_create() 之前调用 cogo_hook_install(COGO_HOOK_TARGET_NET)（socket() 时登记 fd）；在协程里调 hs_run()
 *       并已装 hook 时，poll/accept/recv/send 等待被 hook 挂起 = 协程异步（零线程）。
 *       配合 hs_set_spawn() 注册基于 cogo_go 的适配器时，每个连接在独立协程中处理，一个连接的等待不会
 *       挡住 accept 和其他连接；多工作线程调度器下不同连接可并行。
 */
void hs_run(hs_server_t *hs, volatile sig_atomic_t *exitflag);

/**
 * @brief 一次性响应：状态行 + Content-Type + Content-Length=len + Connection: close + body
 * @param c 连接句柄
 * @param status HTTP 状态码（调用方给定，库不校验范围；常见码输出标准 reason，其余由实现固定映射）
 * @param content_type Content-Type 头；NULL → application/octet-stream
 * @param body 响应体；len==0 时可为 NULL
 * @param len 响应体字节数
 * @return 0 成功，-1 失败（发送失败/已接管/本连接已进入响应状态）
 * @note 与 hs_send_head+hs_send、hs_send_head_chunked+hs_send+hs_send_end 三选一；响应头固定 HTTP/1.1
 *       与 Connection: close；body 原样发送。
 */
int hs_respond(hs_conn_t *c, int status, const char *content_type, const void *body, size_t len);

/**
 * @brief 便捷：application/json 响应（Content-Length = strlen(json)；不校验 JSON 格式）
 * @param json JSON 字符串（NUL 结尾，不得为 NULL，未设防）
 * @return 0 成功，-1 失败
 */
int hs_respond_json(hs_conn_t *c, int status, const char *json);

/**
 * @brief 分段发送：先发响应头（给出准确 Content-Length），随后可 0..N 次 hs_send 填 body
 * @param content_length body 总字节数（必须与后续 hs_send 实际发送总长一致；库不校验，未设防）
 * @param content_type Content-Type 头；NULL → application/octet-stream
 * @return 0 成功，-1 失败（发送失败/已接管/本连接已进入响应状态）
 * @note 与 hs_respond、hs_send_head_chunked 三选一；失败或总长不一致由调用方负责。
 *       无法预知长度（SSE 等流式响应）时改用 hs_send_head_chunked + hs_send + hs_send_end。
 */
int hs_send_head(hs_conn_t *c, int status, const char *content_type, size_t content_length);

/**
 * @brief 流式响应头：发 Transfer-Encoding: chunked 响应头（无 Content-Length，Connection: keep-alive）
 * @param status HTTP 状态码
 * @param content_type Content-Type 头；NULL → application/octet-stream（SSE 传 "text/event-stream"）
 * @return 0 成功，-1 失败（发送失败/已接管/本连接已进入响应状态）
 * @note 与 hs_respond、hs_send_head 三选一；之后每次 hs_send 发一个 HTTP chunk（自动加十六进制长度
 *       前缀与 CRLF），结束时必须调用 hs_send_end 发送终止块 0\r\n\r\n。流式期间连接保持打开，
 *       handler 返回后连接仍会 close（SSE handler 应在循环里持续 hs_send，客户端断开使 hs_send 返回 -1 后再返回）。
 */
int hs_send_head_chunked(hs_conn_t *c, int status, const char *content_type);

/**
 * @brief 分段发送：发 body 数据（定长模式发原始片段；chunked 流式模式每次调用发一个 chunk）
 * @param data 数据指针（len>0 时不得为 NULL，未设防）
 * @param len 本次发送字节数（chunked 模式 len==0 直接返回 0，不发 chunk）
 * @return 0 成功，-1 失败（发送失败/已接管/未发送响应头/响应已结束）
 * @note 定长模式（hs_send_head）库不校验累计长度是否等于 content_length。
 *       chunked 模式（hs_send_head_chunked）自动写 chunk 帧；hs_send_end 之后调用返回 -1。
 */
int hs_send(hs_conn_t *c, const void *data, size_t len);

/**
 * @brief 结束 chunked 流式响应：发送终止块 0\r\n\r\n
 * @return 0 成功，-1 失败（发送失败/已接管/未处于 chunked 响应/响应已结束）
 * @note 仅与 hs_send_head_chunked 配套；成功后再调用 hs_send / hs_send_end 均返回 -1。
 */
int hs_send_end(hs_conn_t *c);

/**
 * @brief 接管连接句柄（WS 升级等）：返回平台 socket 句柄，所有权归调用方，库不再 close/读写
 * @param c 连接句柄
 * @param pending 可选输出：接管时库已从 socket 预读到但尚未消费的字节指针；不需要时传 NULL
 * @param pending_len 可选输出：pending 字节数；pending 与 pending_len 要么同为 NULL，要么同非 NULL
 * @return >=0 成功：POSIX 为 fd（按 int 使用），Windows 为 SOCKET（按 SOCKET 使用）；-1 失败
 * @note 只能在发出任何响应前调用；成功后 hs_respond/hs_send* 均返回 -1，库不关闭该 socket。
 *       Windows 用 closesocket((SOCKET)ret)，POSIX 用 close((int)ret)；失败判断 ret < 0。
 *       握手用请求头在 req->raw[0..req->head_len)，先自行拷走；请求头/连接预读字节均为动态缓冲，
 *       不受 4096 字节限制（大小只受内存限制）。
 *       pending 指向库内连接缓冲，只在当前 handler 返回前有效；若 handler 返回后还要用剩余字节，
 *       必须在返回前拷走（无剩余时 pending 可为 NULL / pending_len=0）。
 */
intptr_t hs_takeover(hs_conn_t *c, const void **pending, size_t *pending_len);

#ifdef __cplusplus
}
#endif
#endif /* HTTPSERVER_H */
