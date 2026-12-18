#ifndef COLLECTION_H
#define COLLECTION_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <string.h>

/**
 * @brief 集合公共头（布局约定）
 * @note  使用范围：Array / Queue / Map —— 三者的 header 结构体都含 length、capacity 两个
 *        size_t 字段，且必须排在 header 末尾（length 在前、capacity 在后，紧邻数据数组
 *        之前）：数据指针往前 16 字节即 {length, capacity}，通用宏 len(x)/cap(x) 据此定位。
 *        Array 整个 header 就是这 16 字节；Queue/Map 在这 16 字节之前另有自有字段。
 *        不属于统一范围：mq（线程安全队列，用 mq_len/mq_cap）、spsc（无锁环，len 由读写
 *        序号派生，用 spsc_len/spsc_cap）、objpool（对象池，非集合类）。
 */
typedef struct Collection
{
	size_t length;   /**< 元素个数 */
	size_t capacity; /**< 容量（最多可存元素数） */
} Collection;

/* 通用访问实现：按字节偏移 + memcpy 读取，避免 (const Collection*) 强转违反严格别名
 * （header 实际类型是 Array/Queue/Map，-O2 下 GCC 可据此误优化，实测 gcc 7.5 aarch64）。 */
static inline size_t _collection_length(const void* handle)
{
	size_t value;
	memcpy(&value, (const char*)handle - sizeof(Collection), sizeof(value));
	return value;
}

static inline size_t _collection_capacity(const void* handle)
{
	size_t value;
	memcpy(&value, (const char*)handle - sizeof(size_t), sizeof(value));
	return value;
}

/**
 * @brief 集合长度（通用访问）
 * @param x 集合句柄（数据数组指针）
 * @return 元素个数
 * @note  使用范围：仅适用于 header 尾部为 {length, capacity} 的集合（array / queue / map）；
 *        mq 用 mq_len(q)，spsc 用 spsc_len(q)。不可当左值（读走 memcpy）。
 */
#define len(x) _collection_length(x)

/**
 * @brief 集合容量（通用访问）
 * @param x 集合句柄（数据数组指针）
 * @return 容量（最多可存元素数）
 * @note  使用范围：仅适用于 header 尾部为 {length, capacity} 的集合（array / queue / map）；
 *        mq 用 mq_cap(q)，spsc 用 spsc_cap(q)。不可当左值（读走 memcpy）。
 */
#define cap(x) _collection_capacity(x)

#ifdef __cplusplus
}
#endif
#endif
