#ifndef COLLECTION_H
#define COLLECTION_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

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

/**
 * @brief 集合长度（通用访问）
 * @param x 集合句柄（数据数组指针）
 * @return 元素个数
 * @note  使用范围：仅适用于 header 尾部为 {length, capacity} 的集合（array / queue / map）；
 *        mq 用 mq_len(q)，spsc 用 spsc_len(q)。
 */
#define len(x) (((const Collection*)(x) - 1)->length)

/**
 * @brief 集合容量（通用访问）
 * @param x 集合句柄（数据数组指针）
 * @return 容量（最多可存元素数）
 * @note  使用范围：仅适用于 header 尾部为 {length, capacity} 的集合（array / queue / map）；
 *        mq 用 mq_cap(q)，spsc 用 spsc_cap(q)。
 */
#define cap(x) (((const Collection*)(x) - 1)->capacity)

#ifdef __cplusplus
}
#endif
#endif
