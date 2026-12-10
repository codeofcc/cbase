#ifndef SPSC_H
#define SPSC_H

#ifdef __cplusplus
extern "C" {
#endif
#include <stddef.h>
/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : spsc.h
 * @brief : SPSC 无锁环形缓冲（单生产者/单消费者），按 mq.h 头指针+宏泛型方式实现。
 * @author : codeofcc
 * @version : 1.0.0
 * @date : 2026/12/10
 * @note 修改记录:
 * - 初始化版本   2026.12.10（自 audioringbuffer.h C++ 模板版转写）
 *
 * 与 mq.h 的关系（同构点与差异点）：
 * - 同构：头结构体紧贴数组之前，句柄即"数组指针"，宏内 (Spsc*)q - 1 取头；
 *   spsc_make(t,cap) 对应 mq_make(t,cap)，spsc_from 对应 mq_from，spsc_cap 对应 mq_cap。
 * - 差异①：mq 是 MPMC 阻塞队列（mutex+cond）；spsc 是 SPSC 无锁——全接口非阻塞，
 *   满写/空读立即返回 0，没有 spsc_push 阻塞版。
 * - 差异②：SPSC 铁律——write 端只允许一个线程调（begin/end_write、push、write），
 *   read 端只允许一个线程调；两端可并发。多写或多读是数据竞争，不检测不报告。
 * - 差异③：容量必须为 2 的幂。静态路径由 SPSC_STATIC 编译期强校验；
 *   spsc_make 运行期校验（非 2 的幂返回 NULL）；spsc_from 请自觉保证（@note 见下）。
 *
 * 容量语义：容量 N 的环形缓冲实际最多存 N-1 个元素（保留一格区分空/满），与原 C++ 版一致。
 *
 * 批量接口不跨界：write/read/begin_* 要求 n <= 容量-当前偏移（不跨数组尾部），
 * 跨界直接失败返回 0/NULL，不做两段拷贝——音频实时路径按固定 block 选容量即可，与原版一致。
 *
 * 零拷贝协议：begin_write 拿到指针后只能写 begin 返回的 n 个元素，随后必须 end_write(n)；
 * begin_read 同理。begin 与 end 之间不得调用本队列其他接口。
 *
 * 内存序：本端序号 relaxed 读；对端序号 acquire 读；发布序号 release 写。
 * MSVC 走 x86/x64 TSO + _ReadWriteBarrier 编译器屏障；GCC/Clang/zig 走 __atomic 内建。
 */

/** cache line 大小：取编译器探测值，缺省 64 */
#if defined(__GCC_DESTRUCTIVE_SIZE)
#define SPSC_CACHE_LINE __GCC_DESTRUCTIVE_SIZE
#else
#define SPSC_CACHE_LINE 64
#endif

/** 成员级对齐：MSVC 用 __declspec(align)，其余用 C11 _Alignas */
#if defined(_MSC_VER)
#define SPSC_ALIGNED(n) __declspec(align(n))
#else
#define SPSC_ALIGNED(n) _Alignas(n)
#endif

/**
 * @brief 环形缓冲头（紧贴数据数组之前）
 * @note  布局恰好占满 2 个 cache line：写端行（write_pos 生产者独占写）+
 *        读端行（read_pos 消费者独占写 + 构造后只读元数据）。
 *        生产者与消费者的必要通信（acquire 读对端序号）发生在各自缓存行上，无伪共享。
 */
typedef struct Spsc
{
	SPSC_ALIGNED(SPSC_CACHE_LINE) volatile size_t write_pos; /**< 写序号，生产者独占写 */
	char _pad_w[SPSC_CACHE_LINE - sizeof(size_t)];           /**< 写端行填充 */
	volatile size_t read_pos;                                /**< 读序号，消费者独占写 */
	size_t capacity;                                         /**< 容量（2 的幂），构造后只读 */
	size_t element_size;                                     /**< 单元素字节数，构造后只读 */
	void *_raw;                                              /**< spsc_make 的原始分配指针，静态实例恒 0 */
	char _pad_r[SPSC_CACHE_LINE - 4 * sizeof(size_t)];       /**< 读端行填充 */
} Spsc;

/**
 * @brief 动态创建环形缓冲（对应 C++ 版 DynamicAudioRingBuffer）
 * @param t 元素类型
 * @param cap 容量，必须为正的 2 的幂
 * @return 数据数组指针（即队列句柄）；容量非法或内存不足返回 NULL
 * @note  分配 cache line 对齐的「Spsc 头 + 数组」连续内存，需 spsc_unmake 回收。
 */
#define spsc_make(t, cap) _spsc_make(sizeof(t), (cap))

/**
 * @brief 销毁动态创建的环形缓冲
 * @param q 队列（spsc_make 的返回值）
 */
#define spsc_unmake(q) _spsc_unmake(q)

/**
 * @brief 通过静态数组构造环形缓冲（对应 C++ 版 StaticAudioRingBuffer，零堆分配）
 * @param buf 数据数组（用户结构体中紧贴 Spsc 头之后的数组成员）
 * @note  数组必须放在结构体中，且上面是 Spsc 变量作为 header，结构体建议整体
 *        SPSC_ALIGNED(SPSC_CACHE_LINE) 对齐（推荐直接用 SPSC_STATIC，自动完成对齐与校验）。
 *        容量 = sizeof(buf)/sizeof(*buf)，必须为 2 的幂（宏内无法校验）。
 */
#define spsc_from(buf)                                                                                            \
	do                                                                                                           \
	{                                                                                                            \
		((Spsc *)(buf) - 1)->write_pos = 0;                                                                      \
		((Spsc *)(buf) - 1)->read_pos = 0;                                                                       \
		((Spsc *)(buf) - 1)->capacity = sizeof(buf) / sizeof(*(buf));                                            \
		((Spsc *)(buf) - 1)->element_size = sizeof(*(buf));                                                      \
		((Spsc *)(buf) - 1)->_raw = 0;                                                                           \
	} while (0)

/** 编译期 2 的幂校验：非 2 的幂展开为负数组尺寸，编译失败 */
#define _RING_POW2_OR_NEG1(cap) ((cap) > 0 && ((cap) & ((cap)-1)) == 0 ? (cap) : -1)

/**
 * @brief 一步定义零堆分配的静态环形缓冲实例（对应 C++ 版 StaticAudioRingBuffer<T,Capacity>）
 * @param name 实例名
 * @param t 元素类型
 * @param cap 容量，编译期常量，必须为正的 2 的幂（否则编译失败）
 * @note  cache line 对齐 + 序号/容量预初始化完成，定义后直接可用；无需 spsc_from。
 *        用法：SPSC_STATIC(rb, float, 1024);
 */
#define SPSC_STATIC(name, t, cap)                                                                                 \
	SPSC_ALIGNED(SPSC_CACHE_LINE) struct                                                                         \
	{                                                                                                            \
		Spsc hdr;                                                                                                \
		t buf[_RING_POW2_OR_NEG1(cap)];                                                                          \
	} name = {{0, {0}, 0, (cap), sizeof(t), 0, {0}}, {0}}

/**
 * @brief 入队一个元素（拷贝语义，非阻塞）
 * @param q 队列
 * @param e 元素（必须是可取地址的左值变量）
 * @return 1 成功，0 队满
 */
#define spsc_push(q, e) _spsc_push((q), &(e), sizeof(*(q)))

/**
 * @brief 出队一个元素（拷贝语义，非阻塞）
 * @param q 队列
 * @param e 接收元素的目标（必须是可取地址的左值变量）
 * @return 1 成功，0 队空
 */
#define spsc_pop(q, e) _spsc_pop((q), &(e), sizeof(*(q)))

/**
 * @brief 批量入队（memcpy 语义，非阻塞，不跨界）
 * @param q 队列
 * @param src 源数组（元素类型与队列一致）
 * @param n 元素个数
 * @return 1 成功，0 队满或跨数组尾部
 */
#define spsc_write(q, src, n) _spsc_write((q), (src), (n), sizeof(*(q)))

/**
 * @brief 批量出队（memcpy 语义，非阻塞，不跨界）
 * @param q 队列
 * @param dst 目标数组
 * @param n 元素个数
 * @return 1 成功，0 队空或跨数组尾部
 */
#define spsc_read(q, dst, n) _spsc_read((q), (dst), (n), sizeof(*(q)))

/**
 * @brief 零拷贝写起点（对应 C++ 版 begin_write）
 * @param q 队列
 * @param n 期望连续写入的元素个数
 * @return 可直接写的元素指针（元素类型）；队满、n 超可写量或跨数组尾部返回 NULL
 * @note  MSVC（无 typeof）下返回 void*，需自行转型；
 *        GCC/Clang/zig 下宏已按元素类型转型。取得指针后必须 spsc_end_write(q, n)。
 */
#if defined(_MSC_VER) && !defined(__clang__)
#define spsc_begin_write(q, n) _spsc_begin_write((q), (n), sizeof(*(q)))
#else
#define spsc_begin_write(q, n) (__typeof__(*(q)) *)_spsc_begin_write((q), (n), sizeof(*(q)))
#endif

/**
 * @brief 提交零拷贝写入（对应 C++ 版 end_write）
 * @param q 队列
 * @param n 本次实际写入的元素个数（<= spsc_begin_write 的 n）
 */
#define spsc_end_write(q, n) _spsc_end_write((q), (n))

/**
 * @brief 零拷贝读起点（对应 C++ 版 begin_read）
 * @param q 队列
 * @param n 期望连续读取的元素个数
 * @return 可直接读的元素指针（const 元素类型）；队空、n 超可读量或跨数组尾部返回 NULL
 * @note  MSVC（无 typeof）下返回 void*。取得指针后必须 spsc_end_read(q, n)。
 */
#if defined(_MSC_VER) && !defined(__clang__)
#define spsc_begin_read(q, n) _spsc_begin_read((q), (n), sizeof(*(q)))
#else
#define spsc_begin_read(q, n) (const __typeof__(*(q)) *)_spsc_begin_read((q), (n), sizeof(*(q)))
#endif

/**
 * @brief 提交零拷贝读取（对应 C++ 版 end_read）
 * @param q 队列
 * @param n 本次实际读取的元素个数（<= spsc_begin_read 的 n）
 */
#define spsc_end_read(q, n) _spsc_end_read((q), (n))

/**
 * @brief 当前可读元素个数（对应 C++ 版 available_read）
 * @param q 队列
 * @return 个数，[0, 容量-1]
 */
#define spsc_len(q) _spsc_len(q)

/**
 * @brief 当前可写元素个数（对应 C++ 版 available_write）
 * @param q 队列
 * @return 个数，[0, 容量-1]
 */
#define spsc_space(q) _spsc_space(q)

/**
 * @brief 队列容量
 * @param q 队列
 * @return 容量（2 的幂）
 */
#define spsc_cap(q) ((const Spsc *)(q) - 1)->capacity

/**
 * @brief 是否为空
 * @param q 队列
 * @return 1 空，0 非空
 */
#define spsc_empty(q) (_spsc_len(q) == 0)

/**
 * @brief 是否为满
 * @param q 队列
 * @return 1 满，0 非满
 */
#define spsc_full(q) (_spsc_space(q) == 0)

/**
 * @brief 清空（对应 C++ 版 reset，但不清零数据区）
 * @param q 队列
 * @note  仅限生产者与消费者都已停在线程外的时刻调用（与原 C++ 版 reset 同一约束）。
 *        数据区不清零（C 无类型信息判断是否算术类型）；需要清零由调用方 memcpy/memset。
 */
void spsc_reset(void *q);

/**
 * @brief 求不小于 v 的最小 2 的幂（对应 C++ 版 next_pow2）
 * @param v 任意非负整数，0 视作 1
 * @return 结果 2 的幂
 */
size_t spsc_next_pow2(size_t v);

/* ---- 内部实现，勿直接调用 ---- */
void *_spsc_make(size_t element_size, size_t capacity);
void _spsc_unmake(void *q);
void *_spsc_begin_write(void *q, size_t n, size_t element_size);
void _spsc_end_write(void *q, size_t n);
void *_spsc_begin_read(void *q, size_t n, size_t element_size);
void _spsc_end_read(void *q, size_t n);
size_t _spsc_push(void *q, const void *element, size_t element_size);
size_t _spsc_pop(void *q, void *element, size_t element_size);
size_t _spsc_write(void *q, const void *src, size_t n, size_t element_size);
size_t _spsc_read(void *q, void *dst, size_t n, size_t element_size);
size_t _spsc_len(const void *q);
size_t _spsc_space(const void *q);

/* ---- 原子原语（头内 static inline，供 .c 与查询接口共用） ---- */
#if defined(_MSC_VER)
#include <intrin.h>
/* x86/x64 为 TSO：load 天然 acquire、store 天然 release，补编译器屏障防止重排即可 */
static __forceinline size_t _spsc_load_acquire(const volatile size_t *p)
{
	size_t v = *p;
	_ReadWriteBarrier();
	return v;
}
static __forceinline void _spsc_store_release(volatile size_t *p, size_t v)
{
	_ReadWriteBarrier();
	*p = v;
}
static __forceinline size_t _spsc_load_relaxed(const volatile size_t *p) { return *p; }
static __forceinline void _spsc_store_relaxed(volatile size_t *p, size_t v) { *p = v; }
#else
static inline size_t _spsc_load_acquire(const volatile size_t *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void _spsc_store_release(volatile size_t *p, size_t v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline size_t _spsc_load_relaxed(const volatile size_t *p) { return __atomic_load_n(p, __ATOMIC_RELAXED); }
static inline void _spsc_store_relaxed(volatile size_t *p, size_t v) { __atomic_store_n(p, v, __ATOMIC_RELAXED); }
#endif

#ifdef __cplusplus
}
#endif
#endif
