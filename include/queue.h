#ifndef QUEUE_H
#define QUEUE_H

#ifdef __cplusplus
extern "C" {
#endif
#include <stddef.h>
#include "collection.h"

/**
 * @brief 循环队列
 * @author xin 2024.3.25
 * @note 修改记录:
 * - 初始化版本   2024.3.25
 * - 添加了peek方法  2026.6.16
 * @note 用法见queue_test
 */

/**
 * @brief 创建队列
 * @param t 元素类型
 * @param cap 容量
 * @return 队列数组
 */
#define queue_make(t, cap) _queue_make(sizeof(t), cap)

/**
 * @brief 通过静态数组构造队列
 * @param q 静态数组，不需要unmake
 * @note 可以使用push、pop、peek、len、cap，需要自行管理cap
 */
#define queue_from(q) do { ((Queue*)q - 1)->length = 0; ((Queue*)q - 1)->capacity = sizeof(q) / sizeof(*q); ((Queue*)q - 1)->start = 0; } while(0)

/**
 * @brief 销毁队列
 * @param q 队列
 */
#define queue_unmake(q) do { _queue_unmake(q); q = 0; } while(0)

/**
 * @brief 入队
 * @param q 队列
 * @param e 元素
 */
#define queue_push(q, e) (_queue_push((void**)(&(q)), (q), sizeof(*(q)), 0, 1), (q)[(((Queue*)(q) - 1)->start + ((Queue*)(q) - 1)->length - 1) % ((Queue*)(q) - 1)->capacity] = e)

/**
 * @brief 入队数组
 * @param q 队列
 * @param e 数组
 * @param l 长度
 */
#define queue_extend(q, e, l) _queue_push((void**)&q, q, sizeof(*q), e, l)

/**
 * @brief 出队
 * @param q 队列
 * @return 队头元素，需要确保len大于0；队空时行为未定义（返回队头槽位旧值）
 */
#define queue_pop(q) (q)[_queue_pop(q, sizeof(*(q)))]

/**
 * @brief 获取队头元素
 * @param q 队列
 * @return 队头元素，需要确保len大于0
 */
#define queue_peek(q) (q)[((Queue*)q - 1)->start]

/**
 * @brief 队列长度
 * @param q 队列
 * @return 长度
 * @note  等价通用宏 len(q)
 */
#define queue_len(q) len(q)

/**
 * @brief 队列容量
 * @param q 队列
 * @return 容量
 * @note  等价通用宏 cap(q)
 */
#define queue_cap(q) cap(q)

/**
 * @brief 清空队列
 * @param q 队列
 */
#define queue_clear(q) do { ((Queue*)q - 1)->length = 0; ((Queue*)q - 1)->start = 0; } while(0)

typedef struct Queue
{
	size_t start;    /* 队首下标（Queue 自有字段） */
	size_t length;   /* 公共头字段（见 collection.h）：须排在 header 末尾，length 在 capacity 前，紧邻数据 */
	size_t capacity; /* 公共头字段：header 最后 16 字节 = {length, capacity}，供通用宏 len()/cap() 定位 */
} Queue;

void* _queue_make(size_t elementSize, size_t queueCap);
void _queue_unmake(void* queue);
size_t _queue_push(void** pQueue, void* queue, size_t elementSize, void* array2, size_t array2Size);
size_t _queue_pop(void* queue, size_t elementSize);
void queue_test();

#ifdef __cplusplus
}
#endif

#endif