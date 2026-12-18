# cbase — C 语言基础库

跨平台 C 基础库：哈希字典、循环队列、线程安全消息队列、动态数组、对象池、线程/锁封装、异步日志、代码段计时。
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
| log | `log.h` | 异步日志（分级、大小切割、历史备份，ERROR 以上同步落盘） |
| codetime | `codetime.h` | 代码段计时（滑动平均） |
| bigint | `bigint.h` | 无符号任意精度大整数（外部缓冲绑定、内部零分配，uint32 limb 低位在前） |
| spsc | `spsc.h` | SPSC 无锁环形缓冲（单生产者/单消费者，容量 2 的幂，零拷贝批量接口，cache line 对齐） |
| sort | `sort.h` | 泛型排序（快排，header-only；`sort_asc`/`sort_desc` 按值、`sort_cmp` 比较函数强类型 `int (*)(const T*, const T*)`，仅完整语句） |
| datetime | `datetime.h` | UTC 墙钟日期时间（接口参照 Go time 包；ns 表示精度，`int64 sec + int32 nsec` 无 2038 问题，民用历换算纯算术，格式模板制） |

## 平台

| 平台 | 编译器 | 状态 |
|---|---|---|
| Linux x86_64 | gcc 15.2（O0/O2/O3 + ASan + UBSan + 静态/动态库）、clang 21 | ✅ 已实测（24 项测试 + ctest + mq 多线程压力全过） |
| Linux aarch64 | gcc 7.5 / glibc 2.27（RK3328 板载原生构建） | ✅ 已实测（24 项测试全过） |
| Windows x64 | MSVC 2022 原生（cl /utf-8 /O2） | ✅ 已实测（24 项测试 + mq 多线程压力全过） |
| Windows x64 / ARM64 | zig cc（mingw 头 + Win32 CRT，PE32+） | ✅ 已实测（24 项测试 + mq 多线程压力全过） |
| Windows x64 | mingw-w64 gcc 13（posix 线程变体，mingw-w64 13.0.0 头/CRT） | ✅ 已实测（24 项测试 + mq 多线程压力全过） |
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
for (int i = 0; i < map_cap(m); i++)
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

## 注意事项

- `mq_pop` 在 GCC/Clang 下是 statement expression，可整体求值（`int v = mq_pop(q);`、`s += mq_pop(q);` 均可）；**消费循环必须带花括号**：MSVC 分支的 mq_pop 是两条语句形态，写在无花括号的 `for`/`while` 循环体里时 unlock 会逃出循环体，导致持锁跨轮死锁（tests/mq44.c 为回归哨兵）。`mq_push` 值无意义。`mq_try_push(q, e)` / `mq_try_pop(q, e)` 可用于判断，但 `e` 必须是可取地址的左值变量。
- `objpool` 的 buffer 由调用方提供且不随 `objpool_destroy` 释放；池满时 `objpool_release` 丢弃该次归还并打印告警（不会越界写），但同对象未满时重复释放无法检出，仍属调用方错误。
- log 的时间戳时区后缀取本机时区（ISO 8601 偏移，如 `+08:00`）。
- map 遍历下标从 **0** 开始到 `map_cap()-1`（下标 `map_cap()` 的末槽是宏用工作槽，不是数据槽）。
- **map 结构体键必须全字节确定**：键按全字节哈希（murmur）+ `memcmp` 判等，结构体 padding 参与其中。**不要把复合字面量直接赋给键变量**（`A a = {0}; a = (A){...};` 在 MSVC 下 padding 是栈残留，同值两变量字节不同即视为不同键，且静默查不到）；正确写法是 `memset` 零初始化后逐字段赋值，插入与查询两侧统一：
  ```c
  A k; memset(&k, 0, sizeof k); k.a = 1; k.b = 123; k.c = 'a';
  map_add(m, k, v);   /* 之后所有 map_get/map_remove 也用同法构造的 k */
  ```
  （tests 内置 2299 MSVC 实测证据：两个复合字面量 padding 分别为 `06 09 00`/`f2 13 d1`，`memcmp` 非零。）字符串键（`const char*`）不受影响（按 `strlen` 哈希）。
- 集合统一头（`collection.h`）：`array`、`queue`、`map` 的 header 末尾固定为 `length`、`capacity` 两个 `size_t`（`length` 在前、紧邻数据），因此三者的句柄通用 `len(x)`/`cap(x)` 均可用；`array_len`/`queue_len`/`map_len`、`array_cap`/`queue_cap`/`map_cap` 是等价别名。适用范围仅 `array`/`queue`/`map`：`mq` 用 `mq_len`/`mq_cap`，`spsc` 用 `spsc_len`/`spsc_cap`，`objpool` 不是集合类。改 header 结构时不得在 `length`/`capacity` 之后追加字段（数据指针前 16 字节必须是 `{length, capacity}`；宏名短 `len`/`cap`，字段名用全称）。`len(x)`/`cap(x)` 只读（memcpy 实现），不能当左值赋值。
- `array`/`queue` 长度增长时地址可能变化，不可跨增容持有指针；需要传参请包在结构体里。
- `sort` 的三个接口均为语句块宏（同 `array_append` 调用点展开思路），仅可作完整语句（`sort_asc(a, n);`），不可用于表达式；`a`、`n` 实参在宏内多次求值，不得带副作用。`sort_cmp` 的比较函数为强类型 `int (*)(const T *, const T *)`（T = 元素类型），返回 qsort 同款语义；排序不稳定，比较须严格弱序。
- `datetime` 只做 UTC 墙钟（时区/闰秒/单调计时/解析不做）；ns 是表示精度非保证精度（Windows 墙钟实际亚毫秒）。民用历换算为纯算术（Hinnant 算法），`datetime_date` 字段越界按算术外推不校验；`datetime_format` 为模板制（字母 y/m/d/H/M/S/f 连续重复次数 = 输出位数，不足补零、超宽自然展开，其余字符原样），返回 snprintf 语义。
