#ifndef MQ_H
#define MQ_H
#include <stddef.h>
#include"thread.h"
/**
 * @brief 循环队列
 * @author xin 2026.6.17
 * @note 修改记录:
 * - 初始化版本   2026.6.17
 */

/**
 * @brief 创建队列
 * @param t 元素类型
 * @param cap 容量
 * @return 队列数组
 */
#define mq_make(t, cap) _mq_make(sizeof(t), cap)

/**
 * @brief 通过静态数组构造队列
 * @param q 静态数组
 * @note  数组必须放在结构体中，且上面是Mq变量作为header,需要unmake。
 */
#define mq_from(q) ((Mq*)q - 1)->length = 0;((Mq*)q - 1)->capacity = sizeof(q) / sizeof(*q); ((Mq*)q - 1)->start = 0; ((Mq*)q - 1)->outside = 1; cond_create(&(((Mq*)q - 1)->_cv)); mutex_create(&(((Mq*)q - 1)->_mtx))

/**
 * @brief 销毁队列
 * @param q 队列
 */
#define mq_unmake(q) _mq_unmake(q)

/**
 * @brief 入队（队满则阻塞）
 * @param q 队列
 * @param e 元素
 */
#define mq_push(q, e) mutex_lock(&(((Mq*)q - 1)->_mtx)),_mq_cond_wait(q),(q[_mq_push(q, sizeof(*q), 0, 1)] = e),cond_broadcast(&(((Mq*)q - 1)->_cv)), mutex_unlock(&(((Mq*)q - 1)->_mtx))

/**
 * @brief 尝试入队（非阻塞，队满返回0）
 * @param q 队列
 * @param e 元素
 * @return 1成功，0队满。只能用变量接收返回值，不可以用于判断。
 */

#define mq_try_push(q, e)  (mutex_lock(&(((Mq*)q - 1)->_mtx)),((Mq*)q - 1)->length < ((Mq*)q - 1)->capacity? ((q[_mq_push( q, sizeof(*q), 0, 1)] = e),cond_broadcast(&(((Mq*)q - 1)->_cv)),1):0) ;  mutex_unlock(&(((Mq*)q - 1)->_mtx))

/**
 * @brief 轮询消息（非阻塞，队列空则立即返回）
 * @param q 队列
 * @param e 接收消息的变量
 * @return 1成功，0队列空或失败
 */
#define mq_try_pop(q, e) _mq_try_pop(q, e, sizeof(*(e)))

/**
 * @brief 等待消息（阻塞，队列空则等待）
 * @param q 队列
 * @return 出队元素，只能用变量接收返回值，不可以用于判断。
 */
#define mq_pop(q)  (mutex_lock(&(((Mq*)q - 1)->_mtx)), (q)[_mq_pop_cond_wait(q, sizeof(*q))]); mutex_unlock(&(((Mq*)q - 1)->_mtx)) 
/**
 * @brief 队列长度
 * @param q 队列
 * @return 长度
 */
#define mq_len(q) ((const Mq*)q - 1)->length

/**
 * @brief 队列容量
 * @param q 队列
 * @return 容量
 */
#define mq_cap(q) ((const Mq*)q - 1)->capacity

/**
 * @brief 清空队列
 * @param q 队列
 */
#define mq_clear(q) mutex_lock(&(((Mq*)q - 1)->_mtx));((Mq*)q - 1)->length = 0; ((Mq*)q - 1)->start = 0; cond_broadcast(&(((Mq*)q - 1)->_cv));mutex_unlock(&(((Mq*)q - 1)->_mtx)) 


typedef struct Mq
{
	size_t length;
	size_t capacity;
	size_t start;
	size_t outside;
	Mutex _mtx;
	Cond _cv;
} Mq;



void* _mq_make(size_t elementSize, size_t queueCap);
void _mq_unmake(void* queue);
size_t _mq_push(void *queue, size_t elementSize, void *array2, size_t array2Size);
size_t _mq_pop_cond_wait(void* queue, size_t elementSize);
void _mq_push_blocking(void *queue, void *element, size_t elementSize);
size_t _mq_try_push(void *queue, void *element, size_t elementSize);
size_t _mq_try_pop(void *queue, void *element, size_t elementSize);
void _mq_pop_blocking(void *queue, void *element, size_t elementSize);
void _mq_cond_wait(void* queue);
void mq_test();

#endif