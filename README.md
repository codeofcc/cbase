# cbase — C 语言基础库

跨平台 C 基础库：哈希字典、循环队列、线程安全消息队列、动态数组、对象池、线程/锁封装、同步日志、崩溃转储、HTTP 接入服务器、代码段计时。
仅依赖 libc + pthread/Win32 API，C11，无第三方依赖。

## 模块

| 模块 | 头文件 | 说明 |
|---|---|---|
| collection | `collection.h` | 集合统一头：`array`/`queue`/`map` 的 header 尾部为 `{length, capacity}`，通用宏 `len(x)`/`cap(x)`（不含 mq、spsc；objpool 非集合类） |
| map | `map.h` | 哈希字典（参考 C# Dictionary，泛型宏，支持任意结构体键值、字符串键自动拷贝） |
| queue | `queue.h` | 循环队列（自动扩容，支持静态数组构造 `queue_from`） |
| mq | `mq.h` | 线程安全循环消息队列（阻塞/非阻塞 push/pop，静态构造 `mq_from`） |
| array | `array.h` | 动态数组（append/extend/remove_at，静态构造 `array_from`） |
| objpool | `objpool.h` | 定长对象池（阻塞/带超时 acquire） |
| thread | `thread.h` | 跨平台线程/互斥/条件变量/信号量/读写锁封装（Win32 API / pthread） |
| log | `log.h` | 同步加锁日志（全局 256 KiB 缓冲、raw fd、分级、大小切割、历史备份，ERROR 以上立即刷出，无后台日志线程） |
| dump | `dump.h` | 崩溃转储（Windows：DbgHelp minidump `.dmp`；Linux/macOS：信号处理器写文本转储 `.dmp.txt`，含信号/寄存器/回溯/内存映射；分析办法见下文「崩溃转储 dump」） |
| codetime | `codetime.h` | 代码段计时（滑动平均） |
| bigint | `bigint.h` | 无符号任意精度大整数（外部缓冲绑定、内部零分配，uint32 limb 低位在前） |
| spsc | `spsc.h` | SPSC 无锁环形缓冲（单生产者/单消费者，容量 2 的幂，零拷贝批量接口，cache line 对齐） |
| sort | `sort.h` | 泛型排序（快排，header-only；`sort_asc`/`sort_desc` 按值、`sort_cmp` 比较函数强类型 `int (*)(const T*, const T*)`，仅完整语句） |
| datetime | `datetime.h` | UTC 墙钟日期时间（接口参照 Go time 包；ns 表示精度，`int64 sec + int32 nsec` 无 2038 问题，民用历换算纯算术，格式模板制） |
| httpserver | `httpserver.h` | 极简 HTTP/1.1 接入服务器（单请求/连接；动态请求头/body 无 4096 上限、chunked 请求体、定长或 chunked 流式响应（SSE）；单线程阻塞串行、零线程，可选 `hs_set_spawn` 钩子做每连接任务并发；路由/中间件/静态文件映射（`hs_static`）/嵌入目录包（`hs_static_asset`，C23 `#embed`）/响应/连接接管；cogo netio hook 下自动协程异步） |

## 平台

| 平台 | 编译器 | 状态 |
|---|---|---|
| Linux x86_64 | gcc 15.2（O0/O2/O3 + ASan + UBSan + 静态/动态库）、clang 21 | ✅ 已实测（27 项测试 + ctest + mq 多线程压力全过） |
| Linux aarch64 | gcc 7.5 / glibc 2.27（RK3328 板载原生构建） | ✅ 已实测（27 项测试全过） |
| Windows x64 | MSVC 2022 原生（cl /utf-8 /O2） | ✅ 已实测（27 项测试 + mq 多线程压力全过） |
| Windows x64 / ARM64 | zig cc（mingw 头 + Win32 CRT，PE32+） | ✅ 已实测（27 项测试 + mq 多线程压力全过） |
| Windows x64 | mingw-w64 gcc 13（posix 线程变体，mingw-w64 13.0.0 头/CRT） | ✅ 已实测（27 项测试 + mq 多线程压力全过） |
| macOS | clang | 源码级支持（pthread 路径，未实测） |

## 接入方式

### 1. FetchContent（推荐）

```cmake
include(FetchContent)
FetchContent_Declare(cbase
    GIT_REPOSITORY https://github.com/codeofcc/cbase.git
    GIT_TAG        v1.0.3   # 或 main
)
FetchContent_MakeAvailable(cbase)

target_link_libraries(你的目标 PRIVATE cbase)   # 或 cbase::cbase
```

### 2. add_subdirectory（子模块/子目录）

```cmake
add_subdirectory(cbase)
target_link_libraries(你的目标 PRIVATE cbase)
```

### 3. 安装后 find_package

```bash
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/your/prefix
cmake --build build
cmake --install build
```

```cmake
find_package(cbase 1.0 CONFIG REQUIRED)
target_link_libraries(你的目标 PRIVATE cbase::cbase)
```

## 构建与测试

```bash
cmake -S . -B build -DCBASE_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
# 或直接跑 ./build/cbase_test 看各模块 "xxx passed!" 输出
```

注意：测试桩沿用库内自带的 `*_test()`，失败时只打印 `error`（不改退出码），请以输出中是否出现 `error` 为准。

## 使用示例

```c
#include "map.h"
#include "array.h"
#include "queue.h"
#include "mq.h"

// 字典：字符串键（自动深拷贝）→ int
map(const char*, int)* m = map_make(const char*, int);
map_add(m, "hello", 42);
int v = map_get(m, "hello");            // 查不到返回零值
if (!map_try_get(m, "xx", &v)) { /* 未命中 */ }
map_remove(m, "hello");
map_unmake(m);

// 遍历：下标 0..cap-1，map_is_entry 判定是否有效槽位
for (int i = 0; i < cap(m); i++)
    if (map_is_entry(m[i])) { /* m[i].key / m[i].value */ }

// 动态数组
int* a = array_make(int, 0, 0);
array_append(a, 7);
int n = len(a);                          // 通用长度宏（array/queue/map 通用）
array_unmake(a);

// 循环队列（自动扩容）
int* q = queue_make(int, 10);
queue_push(q, 1);
int head = queue_pop(q);
queue_unmake(q);

// 线程安全消息队列（阻塞式）
int* mq = mq_make(int, 64);
mq_push(mq, 1);                          // 队满阻塞
int msg = mq_pop(mq);                    // 队空阻塞
mq_unmake(mq);
```

## 崩溃转储（dump）

原 C++ `AC::DumpHelper` 的 C 版，接口一一对应，分平台实现：

| 平台 | 机制 | 输出 | 文件命名 |
|---|---|---|---|
| Windows | `SetUnhandledExceptionFilter` + DbgHelp `MiniDumpWriteDump(MiniDumpNormal)` | minidump（WinDbg / cdb / VS 可开） | `.dmp` |
| Linux / macOS | `sigaction(SA_SIGINFO \| SA_RESETHAND)` 处理 `SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT`，写文本后恢复 `SIG_DFL` 重发信号（保留“被信号杀死”语义） | 文本崩溃转储 | `.dmp.txt` |
| 其他平台 | 空实现 | — | — |

默认关闭；`dump_set_enabled(1)` 才安装处理器（非线程安全，会覆盖本进程已有的同信号处理器）。无第三方依赖（POSIX 只用 libc，Windows 链接系统 `dbghelp`）。快照接口 `dump_snapshot(path)` 立即写指定路径（POSIX 用 `getcontext` 取寄存器，不依赖崩溃）。

```c
#include "dump.h"

dump_set_directory("logs/dump");    /* 空串恢复默认 "."；自动递归建目录、自动补分隔符 */
dump_set_max_file_count(200);       /* 默认 500，<=0 不限制；只轮转本模块命名格式的 .dmp/.dmp.txt */
dump_set_enabled(1);                /* 0 关闭并恢复 SIG_DFL */
dump_snapshot("logs/dump/manual.dmp.txt");  /* 手动快照：不受目录/轮转/命名规则约束 */
```

崩溃自动文件名为 14 位本地时间戳 `YYYYMMDDHHMMSS` + 平台后缀（如 `20261218171936.dmp.txt`）。轮转只扫目标目录直接子文件，按文件名时间戳从最老删起，写完后目录内不超过 `count` 个。

### 文本转储（.dmp.txt）格式

```
==== cbase crash dump (text v1) ====
# Symbolize: build with -g, then addr2line -e <module> -f -C -i <module_offset>
# module_offset = address - module base (MAPS line of that module with offset 0; PIE/.so)
# non-PIE executable: use the absolute address directly. See README section dump.
KIND CRASH                  ← CRASH=崩溃自动转储，SNAPSHOT=dump_snapshot
TIME 2026-12-18 17:19:36
PID 1228621 TID 1228621     ← TID 仅 Linux
SIGNAL 11 (SIGSEGV) CODE 1 ADDR 0x0   ← 仅 CRASH：信号号、si_code、故障地址 si_addr
REGISTERS
RIP 0x579bc7f5246a          ← x86_64：RIP/RSP/RBP/EFL/RAX...R15；aarch64：X0..X30/SP/PC/PSTATE
RSP 0x7ffd1a0989d0
...
BACKTRACE
FRAME 0 0x579bc7f53eca      ← 信号处理器内 backtrace() 采到的绝对地址
FRAME 1 0x579bc7f5538a
...
MAPS
579bc7f51000-579bc7f52000 r--p 00000000 00:24 143634 /tmp/dump_demo/demo   ← offset 00000000 行 = 模块基址
579bc7f52000-579bc7f56000 r-xp 00001000 00:24 143634 /tmp/dump_demo/demo
...
==== end ====
```

### 如何分析生成的 .dmp.txt（定位代码行）

前提：崩溃程序的二进制保留了调试信息（编译加 `-g`，发布文件不要 strip；分析时使用**与崩溃版本完全一致的二进制**）。没有调试信息的二进制只能得到地址，第三方/系统 `.so` 需用其带符号的对应版本（或安装 debuginfo）。

1. **看信号**：`SIGNAL 11 (SIGSEGV) CODE 1 ADDR 0x0` → 空指针解引用；`CODE 2`（SEGV_ACCERR）→ 访问权限；`SIGABRT` → abort/断言。
2. **取崩溃点的寄存器地址**：`REGISTERS` 里的 `RIP`（x86_64）或 `PC`（aarch64）是内核捕获的崩溃指令地址，最可靠。
3. **换算模块内偏移**（PIE 可执行文件与 `.so` 需要，现代 Linux gcc 默认 PIE）：
   - 在 `MAPS` 找到包含该地址的那一行，看它属于哪个模块文件；
   - 取该模块在 `MAPS` 中**第一条文件偏移为 `00000000`** 的映射行（通常是 `r--p`），其起始地址即模块基址 `base`；
   - `offset = address - base`。非 PIE（`ET_EXEC`）可执行文件地址固定，直接用绝对地址。
4. **addr2line 换算**：

   ```bash
   # 以 demo 为例：RIP=0x579bc7f5246a，demo 的行是 579bc7f51000-579bc7f52000 r--p 00000000 ... /tmp/dump_demo/demo
   # base = 0x579bc7f51000，offset = 0x579bc7f5246a - 0x579bc7f51000 = 0x146a
   addr2line -e demo -f -C -i 0x146a
   # level3
   # /tmp/dump_demo/demo.c:3
   # level2
   # /tmp/dump_demo/demo.c:4
   # level1
   # /tmp/dump_demo/demo.c:5
   # main
   # /tmp/dump_demo/demo.c:6
   ```

   `-f` 输出函数名，`-C` 还原 C++ 名字，`-i` 展开内联帧（一行崩溃点可能对应多级内联调用）。
   等价写法：`gdb -batch -ex "info line *0x146a" -ex "list *0x146a" demo`。
5. **读调用栈**：`BACKTRACE` 的地址同样按“各自所属模块的 base”换算（不要拿主程序的 base 去算 libc 地址）。`FRAME 0..2` 通常是转储处理器自身与 libc 信号恢复路径；崩溃线程的调用栈从与 `RIP` 相同的那一帧开始往下（上例 `FRAME 3 = 0x579bc7f5246a` 即崩溃点，`FRAME 4/5` 在 libc，`FRAME 6` 回到主程序）。
6. **编译选项建议**：`-g -O2 -fno-omit-frame-pointer -fno-optimize-sibling-calls`。`-O2` 的尾调用/内联可能让 `BACKTRACE` 少帧（本次实测 7 帧完整；尾调用场景会少），行号定位以 `RIP`/`PC` + `addr2line -i` 为准。macOS 无 `/proc/self/maps` 且寄存器未解码，`MAPS` 段只有说明文字，需用 lldb/atos 按绝对地址定位（macOS 仅源码级支持，未实测）。
7. **Windows minidump（.dmp）**：
   - WinDbg / cdb（需 PDB 在符号路径，或与 exe 同目录）：

     ```bat
     cdb -z 20261218171936.dmp -y <符号目录> -c ".ecxr; k; .frame /r 0; l+; q"
     ```

     `.ecxr` 切到异常上下文，`k` 看崩溃栈，`l+` 看源码行（exe/PDB 匹配时）；WinDbg 图形版 `File → Open Crash Dump` 后 `!analyze -v`。
   - Visual Studio：直接打开 `.dmp`，配好 exe/PDB 路径后点「使用仅限本机调试进行调试」。
   - 编译时保留 `.pdb`（MSVC `/Zi` + 不删除；MinGW/zig 用 `-g` 保留 DWARF），exe 与 PDB/DWARF 版本必须与崩溃时一致。

## HTTP 接入服务器（httpserver）

单线程、阻塞串行的极简 HTTP/1.1 接入层：零线程、零第三方依赖，只用 libc + 平台 socket（POSIX / winsock2）。默认单连接串行；也可用 `hs_set_spawn()` 注册连接任务调度器（如 cogo_go 适配器），让每个 accept 的连接在独立任务中执行、`hs_run()` 继续 accept，从而一个连接的阻塞等待不会挡住其他连接与 accept。不依赖 cogo；但先调用 `cogo_hook_install(COGO_HOOK_TARGET_NET)` 再 `hs_create()`，并把 `hs_run()` 放到协程里运行时，阻塞等待被 cogo netio hook 挂起，同一份代码即协程异步。

- 单请求语义：每连接只处理一个请求，handler 返回后 close（定长响应头带 `Connection: close`；chunked 流式响应头带 `Connection: keep-alive` 供 SSE 等长连接期间持续发送，handler 返回后连接仍关闭）；不支持 keep-alive 多请求 / pipeline / `Expect: 100-continue`。请求头（含结尾 `\r\n\r\n`）与 body 都用 cbase `array` 动态扩容、无 4096 字节上限（只受内存限制）；请求体支持 `Content-Length` 或 `Transfer-Encoding: chunked`（大小写不敏感，仅单值 `chunked`；chunk 数据解码后连续存入 `req->body`，chunk 扩展/trailer 忽略；同时带 `Content-Length` 与 `Transfer-Encoding` 或其它 TE 值视为 400）。`req->raw` 为请求头 +（解码后的）body，NUL 结尾于 `raw[head_len+body_len]`。
- 流程：accept → 解析请求 → 中间件链（按注册顺序，返回非 0 拦截）→ 路由 handler → close。路由按方法分 map：9 个常用方法（GET/HEAD/POST/PUT/DELETE/CONNECT/OPTIONS/TRACE/PATCH）用固定数组槽，其它方法（如 WebDAV 的 `PROPFIND`/`MKCOL`、自定义方法等）按 method 名动态放入扩展 map，NULL/`"*"` 单独存入任意方法 map；查找先查请求方法自己的 map（常用数组或扩展 map），未命中再查任意方法 map；同一方法 map 内先精确查 path（哈希直查），未命中再扫末尾 `*` 的前缀键、多个前缀命中取最长前缀；同一 method+path 重复注册由 map 覆盖（后注册生效）。解析失败自动回 400（body `bad request\n`），路由不命中自动回 404（body `not found\n`）。
- 响应（三选一）：`hs_respond` / `hs_respond_json` 一次性响应；`hs_send_head` + 0..N 次 `hs_send` 定长分段响应；`hs_send_head_chunked` + 0..N 次 `hs_send`（每次一个 chunk）+ `hs_send_end` 的 chunked 流式响应（SSE 等）。`hs_takeover` 交出 socket 所有权（WebSocket 升级等），可带出库已预读的动态 pending 字节（不受 4096 限制）。
- 连接任务并发：`hs_set_spawn(hs, spawn, user)` 在 `hs_run()` 前设置任务调度器（`typedef int (*hs_spawn_fn)(hs_task_fn fn, void *arg, void *user)`）；`spawn` 返回 0 表示已调度且之后恰好调用一次 `fn(arg)`，返回非 0 时库立即关闭该连接（宿主可用返回非 0 对新连接施加背压；库自身不限制活跃连接数）。每个连接拥有独立 `hs_conn_t`，连接流程与串行模式相同；任务可交错/并行执行，handler/中间件/`user` 共享数据须调用方自行同步。cbase 自身不创建线程，执行环境由宿主提供（如 cogo_go）；纯 CPU 长计算仍会占住宿主工作线程。
- 静态文件：`hs_static(hs, url_path, file_dir)` 在 `hs_run()` 前把 URL 前缀映射到本地目录，自动注册 GET/HEAD 的精确路径 + 末尾 `*` 前缀路由（同一路径重复注册由路由 map 覆盖；最长前缀优先）。请求相对路径做 `%XX` 解码，拒绝 NUL、反斜杠、冒号、解码后以 `/` 开头的绝对路径、以 `..` 开头的路径段及非法 `%` 转义（400/403）；相对路径为空或以 `/` 结尾补 `index.html`，不做目录列表/自动重定向。命中普通文件后按扩展名设置 `Content-Type`（文本类带 `charset=utf-8`，未知为 `application/octet-stream`），GET 用 `hs_send_head` + `hs_send` 流式发送，HEAD 只发响应头（含准确 `Content-Length`）；缺失或非普通文件回 404。不做 realpath/符号链接越界校验。
- 嵌入目录包：`hs_static_asset(hs, url_path, bundle, bundle_size)` 与 `hs_static` 共用 URL 前缀/路径解码/MIME/GET/HEAD/错误码语义，但资源来自内存目录包而不读本地文件；目录包是单个 `.cpack` 文件（`CBASE_ASSET_DIR 1` 格式，索引 + 原始字节拼接，零压缩、零依赖），用 CMake 脚本从整个目录生成，再用 C23 `#embed` 嵌入为 `static const unsigned char` 数组。目录包格式、完整 CMake 生成脚本和调用示例都记录在 `include/httpserver.h` 的 `hs_static_asset` 接口注释中；该声明仅在 C23 且支持 `__has_embed` 时暴露；实现本身不使用 `#embed`，始终编译进 `libcbase.a` 并导出符号，以便按 C23 编译的消费方（如 `web_embed.c`）链接按 C11 构建的库。注册时解析一次索引（`bundle` 不拷贝，须存活到 `hs_destroy()`），请求时查内存索引并直接发送 `.rodata` 数据切片。
- 生命周期：注册的 method/path 由库拷贝；路由/中间件数量无固定上限（map/array 动态扩容，只受内存限制）；路由/中间件/静态映射须在 `hs_run()` 前注册完；`hs_run` 用 `poll`（POSIX）/ `WSAPoll`（Windows）约 100ms 超时轮询 + 非阻塞 accept 检查 `*exitflag`；默认串行模式无读超时、慢客户端会阻塞后续连接；spawn 模式下 `exitflag` 置位后停止 accept 并等待所有活跃连接任务结束再返回（请求处理期间不打断），无读超时，慢客户端占用一个连接任务直到完成/断开。
- 不设防：除头文件注明可为 NULL 的参数外，句柄/指针传 NULL 会崩溃。`hs_create(bind_ip, port)` 按 IPv4 点分十进制绑定（NULL/`""`/`"0.0.0.0"` 为 INADDR_ANY，非法 IPv4 返回 NULL）；`port` 取 1..65535，传 `0` 由系统分配空闲端口并用 `hs_port(hs)` 查询实际端口（`<0` 或 `>65535` 返回 NULL）。

```c
#include "httpserver.h"

static void on_hello(hs_conn_t *c, const hs_request_t *req, void *user)
{
    (void)req;
    (void)user;
    hs_respond(c, 200, "text/plain", "hello\n", 6);
}

int main(void)
{
    volatile sig_atomic_t stop = 0;
    hs_server_t *hs = hs_create("127.0.0.1", 8080);
    if (!hs) return 1;
    hs_handle(hs, "GET", "/hello", on_hello, NULL);
    hs_run(hs, &stop);      /* 其他线程/信号处理器里置 stop = 1 退出 */
    hs_destroy(hs);
    return 0;
}
```

## 注意事项

- `mq_pop` 在 GCC/Clang 下是 statement expression，可整体求值（`int v = mq_pop(q);`、`s += mq_pop(q);` 均可）；**消费循环必须带花括号**：MSVC 分支的 mq_pop 是两条语句形态，写在无花括号的 `for`/`while` 循环体里时 unlock 会逃出循环体，导致持锁跨轮死锁（tests/mq44.c 为回归哨兵）。`mq_push` 值无意义。`mq_try_push(q, e)` / `mq_try_pop(q, e)` 可用于判断，但 `e` 必须是可取地址的左值变量。
- `objpool` 的 buffer 由调用方提供且不随 `objpool_destroy` 释放；池满时 `objpool_release` 丢弃该次归还并打印告警（不会越界写），但同对象未满时重复释放无法检出，仍属调用方错误。
- log 采用 zap/glog 式同步路径：调用线程锁外过滤/格式化，锁内追加全局 256 KiB 缓冲，缓冲满、超过 30 秒后的下一次写入、ERROR 及以上、正常退出（atexit）时 raw fd 写出；不再创建 `writeThread`，也没有显式 flush 接口，`_Exit`/崩溃会丢未刷出的 WARN/INFO 尾部。ERROR 及以上刷出缓冲并写当前行；所有日志仍同步写控制台（raw write）。时间戳时区后缀取本机时区（ISO 8601 偏移，如 `+08:00`）。`LOG_SET_LOCK` 可在首次配置/日志前注入锁回调（cogo 宿主传 `cogo_mutex`；不调用则用内部 OS 锁）；cogo 下必须先 `cogo_hook_install(COGO_HOOK_TARGET_FILE)`，日志文件在第一次写出时延迟打开。cogo FILE hook 不覆盖 stdout、`fsync` 以及 `rename`/`mkdir` 等元数据操作。
- map 遍历下标从 **0** 开始到 `cap()-1`（下标 `cap()` 的末槽是宏用工作槽，不是数据槽）。
- **map 结构体键必须全字节确定**：键按全字节哈希（murmur）+ `memcmp` 判等，结构体 padding 参与其中。**不要把复合字面量直接赋给键变量**（`A a = {0}; a = (A){...};` 在 MSVC 下 padding 是栈残留，同值两变量字节不同即视为不同键，且静默查不到）；正确写法是 `memset` 零初始化后逐字段赋值，插入与查询两侧统一：
  ```c
  A k; memset(&k, 0, sizeof k); k.a = 1; k.b = 123; k.c = 'a';
  map_add(m, k, v);   /* 之后所有 map_get/map_remove 也用同法构造的 k */
  ```
  （tests 内置 2299 MSVC 实测证据：两个复合字面量 padding 分别为 `06 09 00`/`f2 13 d1`，`memcmp` 非零。）字符串键（`const char*`）不受影响（按 `strlen` 哈希）。
- 集合统一头（`collection.h`）：`array`、`queue`、`map` 的 header 末尾固定为 `length`、`capacity` 两个 `size_t`（`length` 在前、紧邻数据），因此三者的句柄通用 `len(x)`/`cap(x)` 均可用（无模块级 len/cap 别名宏，统一用 `len(x)`/`cap(x)`）。适用范围仅 `array`/`queue`/`map`：`mq` 用 `mq_len`/`mq_cap`，`spsc` 用 `spsc_len`/`spsc_cap`，`objpool` 不是集合类。改 header 结构时不得在 `length`/`capacity` 之后追加字段（数据指针前 16 字节必须是 `{length, capacity}`；宏名短 `len`/`cap`，字段名用全称）。`len(x)`/`cap(x)` 只读（memcpy 实现），不能当左值赋值。
- `array`/`queue` 长度增长时地址可能变化，不可跨增容持有指针；需要传参请包在结构体里。
- `sort` 的三个接口均为语句块宏（同 `array_append` 调用点展开思路），仅可作完整语句（`sort_asc(a, n);`），不可用于表达式；`a`、`n` 实参在宏内多次求值，不得带副作用。`sort_cmp` 的比较函数为强类型 `int (*)(const T *, const T *)`（T = 元素类型），返回 qsort 同款语义；排序不稳定，比较须严格弱序。
- `datetime` 只做 UTC 墙钟（时区/闰秒/单调计时/解析不做）；ns 是表示精度非保证精度（Windows 墙钟实际亚毫秒）。民用历换算为纯算术（Hinnant 算法），`datetime_date` 字段越界按算术外推不校验；`datetime_format` 为模板制（字母 y/m/d/H/M/S/f 连续重复次数 = 输出位数，不足补零、超宽自然展开，其余字符原样），返回 snprintf 语义。
- `dump` 默认关闭；启用后占用 `SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT` 处理器，关闭恢复 `SIG_DFL`（原 C++ 的 Windows 行为对应 `SetUnhandledExceptionFilter(NULL)`）。POSIX 崩溃转储在信号上下文里尽力而为（无堆分配，但 `backtrace`/目录枚举/时区换算非严格 async-signal-safe）；多线程同时崩溃时 `SA_RESETHAND` 保证只写一份转储，其余线程直接按默认动作终止。`dump_set_directory` 目录长度上限 1000 字节（含分隔符），超长打印错误并保持原值。文本转储要定位到行号需保留带 `-g` 的对应二进制，方法见「崩溃转储 dump」章节。
- `httpserver` 不设防（除头文件注明可为 NULL 的参数外传 NULL 会崩）；每连接单请求，handler 返回后 close（chunked 流式响应期间 `Connection: keep-alive`），不支持 keep-alive 多请求 / pipeline / `Expect: 100-continue`；请求头、body、pending 用 cbase `array` 动态扩容，无 4096 上限（只受内存限制）；请求体支持 `Content-Length` 与 `Transfer-Encoding: chunked`，响应支持定长与 chunked 流式（`hs_send_head_chunked`+`hs_send`+`hs_send_end`）；`hs_static` 静态映射支持 GET/HEAD、MIME、`index.html`、路径穿越防护，不做符号链接越界校验；`hs_static_asset` 嵌入目录包声明仅在 C23 且支持 `__has_embed` 时暴露（实现无条件编译进库，供 C23 消费方链接 C11 构建的 `libcbase.a`），目录包路径须相对安全且 `bundle` 存活到 `hs_destroy()`；解析失败自动 400、路由不命中自动 404；路由/中间件数量无固定上限，须在 `hs_run()` 前注册；默认单线程串行、无读超时、慢客户端会阻塞后续连接；设置 `hs_set_spawn()` 后每连接独立任务并发（库不限制活跃连接数，`exitflag` 退出等待活跃任务排空），handler/中间件共享数据需自行同步；cogo 下须先 `cogo_hook_install(COGO_HOOK_TARGET_NET)` 再 `hs_create()`。
