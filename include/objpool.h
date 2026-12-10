#ifndef OBJPOOL_H
#define OBJPOOL_H

#include <stddef.h>


/*
 * @brief 创建对象池
 * @param T 对象类型
 * @param buffer 预分配的对象缓冲区
 * @param count 对象数量
 * @return 对象池指针，失败返回NULL
 */
#define objpool_make(T, buffer, count) _objpool_make(sizeof(T), buffer, count)

/**
 * @brief 销毁对象池
 * @param pool 对象池指针
 */
#define objpool_destroy(pool) _objpool_destroy(pool)

/**
 * @brief 获取一个对象（阻塞）
 * @param pool 对象池指针
 * @return 对象指针，超时返回NULL
 */
#define objpool_acquire(pool) _objpool_acquire(pool)

/**
 * @brief 获取一个对象（带超时）
 * @param pool 对象池指针
 * @param ms 超时毫秒数，-1表示无限等待
 * @return 对象指针，超时返回NULL
 */
#define objpool_acquire_timed(pool, ms) _objpool_acquire_timed(pool, ms)

/**
 * @brief 归还一个对象
 * @param pool 对象池指针
 * @param obj 对象指针
 */
#define objpool_release(pool, obj) _objpool_release(pool, obj)

/**
 * @brief 获取空闲对象数量
 * @param pool 对象池指针
 * @return 空闲对象数量
 */
#define objpool_available(pool) (((size_t*)(pool))[0])

/**
 * @brief 获取总对象数量
 * @param pool 对象池指针
 * @return 总对象数量
 */
#define objpool_total(pool) (((size_t*)(pool))[1])

// 内部实现函数
void* _objpool_make(size_t elemSize, void* buffer, int count);
void _objpool_destroy(void* pool);
void* _objpool_acquire(void* pool);
void* _objpool_acquire_timed(void* pool, int ms);
void _objpool_release(void* pool, void* obj);

#endif // OBJECTPOOL_H