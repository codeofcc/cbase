#include "mq.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

void *_mq_make(size_t elementSize, size_t queueCap)
{
    Mq *q = malloc(elementSize * queueCap + sizeof(Mq));
    if (q)
    {
        q->capacity = queueCap;
        q->length = 0;
        q->start = 0;
        q->outside = 0;
        cond_create(&q->_cv);
        mutex_create(&q->_mtx);
        return q + 1;
    }
    return NULL;
}

void _mq_unmake(void *queue)
{
    Mq *q = (Mq *)queue - 1;
    cond_destroy(&q->_cv);
    mutex_destroy(&q->_mtx);
    if (!q->outside)
        free(q);
}

size_t _mq_pop_cond_wait(void *queue, size_t elementSize)
{
    Mq *q = (Mq *)queue - 1;
    while (q->length == 0)
        cond_wait(&q->_cv, &q->_mtx);
    size_t idx = q->start;
    q->start++;
    if (q->start >= q->capacity)
        q->start -= q->capacity;
    q->length--;
    cond_broadcast(&q->_cv);
    return idx;
}

size_t _mq_push(void *queue, size_t elementSize, void *array2, size_t array2Size)
{
    Mq *q = (Mq *)queue - 1;
    size_t pos = q->start + q->length;
    if (pos >= q->capacity)
        pos -= q->capacity;
    if (array2)
        memcpy((char *)queue + elementSize * pos, array2, elementSize * array2Size);
    q->length += array2Size;
    return pos;
}

void _mq_push_blocking(void *queue, void *element, size_t elementSize)
{
    Mq *q = (Mq *)queue - 1;
    mutex_lock(&q->_mtx);
    while (q->length >= q->capacity)
        cond_wait(&q->_cv, &q->_mtx);
    size_t pos = q->start + q->length;
    if (pos >= q->capacity)
        pos -= q->capacity;
    memcpy((char *)queue + elementSize * pos, element, elementSize);
    q->length++;
    cond_broadcast(&q->_cv);
    mutex_unlock(&q->_mtx);
}

size_t _mq_try_push(void *queue, void *element, size_t elementSize)
{
    Mq *q = (Mq *)queue - 1;
    mutex_lock(&q->_mtx);
    if (q->length >= q->capacity)
    {
        mutex_unlock(&q->_mtx);
        return 0;
    }
    size_t pos = q->start + q->length;
    if (pos >= q->capacity)
        pos -= q->capacity;
    memcpy((char *)queue + elementSize * pos, element, elementSize);
    q->length++;
    cond_broadcast(&q->_cv);
    mutex_unlock(&q->_mtx);
    return 1;
}

size_t _mq_try_pop(void *queue, void *element, size_t elementSize)
{
    Mq *q = (Mq *)queue - 1;
    mutex_lock(&q->_mtx);
    if (!q->length)
    {
        mutex_unlock(&q->_mtx);
        return 0;
    }
    memcpy(element, (char *)queue + elementSize * q->start, elementSize);
    q->start++;
    if (q->start >= q->capacity)
        q->start -= q->capacity;
    q->length--;
    cond_broadcast(&q->_cv);
    mutex_unlock(&q->_mtx);
    return 1;
}

void _mq_pop_blocking(void *queue, void *element, size_t elementSize)
{
    Mq *q = (Mq *)queue - 1;
    mutex_lock(&q->_mtx);
    while (!q->length)
        cond_wait(&q->_cv, &q->_mtx);
    memcpy(element, (char *)queue + elementSize * q->start, elementSize);
    q->start++;
    if (q->start >= q->capacity)
        q->start -= q->capacity;
    q->length--;
    cond_broadcast(&q->_cv);
    mutex_unlock(&q->_mtx);
}

void _mq_cond_wait(void *queue)
{
    Mq *q = (Mq *)queue - 1;
    while (q->length >= q->capacity)
        cond_wait(&q->_cv, &q->_mtx);
}

static void test0()
{
    // 测试 mq_make, mq_push, mq_pop, mq_len, mq_unmake
    int *q = mq_make(int, 10);
    if (mq_len(q) != 0 || mq_cap(q) != 10)
    {
        printf("test0 error 1\n");
        return;
    }

    for (int i = 0; i < 10; i++)
        mq_push(q, i);
    if (mq_len(q) != 10)
    {
        printf("test0 error 2\n");
        return;
    }

    for (int i = 0; i < 10; i++)
    {
        int v = mq_pop(q);
        if (v != i)
        {
            printf("test0 error 3\n");
            return;
        }
    }
    if (mq_len(q) != 0)
    {
        printf("test0 error 4\n");
        return;
    }

    mq_unmake(q);
    printf("test0 passed!\n");
}

static void test1()
{
    // 测试 mq_try_push, mq_try_pop
    int *q = mq_make(int, 5);
    int ret;
    // try_push 直到队满
    for (int i = 0; i < 5; i++)
    {
        ret = mq_try_push(q, i);
        if (!ret)
        {
            printf("test1 error 1\n");
            return;
        }
    }
    // 队满后再 try_push 应返回 0
    ret = mq_try_push(q, 100);
    if (ret)
    {
        printf("test1 error 2\n");
        return;
    }

    // try_pop 直到队空
    for (int i = 0; i < 5; i++)
    {
        int v;
        if (!mq_try_pop(q, &v))
        {
            printf("test1 error 3\n");
            return;
        }
        if (v != i)
        {
            printf("test1 error 4\n");
            return;
        }
    }
    // 队空后再 try_pop 应返回 0
    int v;
    if (mq_try_pop(q, &v))
    {
        printf("test1 error 5\n");
        return;
    }

    mq_unmake(q);
    printf("test1 passed!\n");
}

static void test2()
{
    // 测试 mq_clear
    int *q = mq_make(int, 10);

    for (int i = 0; i < 10; i++)
        mq_push(q, i);
    if (mq_len(q) != 10)
    {
        printf("test2 error 1\n");
        return;
    }

    mq_clear(q);
    if (mq_len(q) != 0)
    {
        printf("test2 error 2\n");
        return;
    }

    // 清空后可以重新入队
    mq_push(q, 999);
    if (mq_len(q) != 1)
    {
        printf("test2 error 3\n");
        return;
    }

    mq_unmake(q);
    printf("test2 passed!\n");
}

static void test3()
{
    // 测试 mq_from (静态数组构造)
    typedef struct
    {
        Mq _header;
        int a[20];
    } testFrom;
    testFrom t;
    mq_from(t.a);

    if (mq_cap(t.a) != 20 || mq_len(t.a) != 0)
    {
        printf("test3 error 1\n");
        return;
    }

    for (int i = 0; i < 20; i++)
        mq_push(t.a, i);
    if (mq_len(t.a) != 20)
    {
        printf("test3 error 2\n");
        return;
    }

    for (int i = 0; i < 20; i++)
    {
        int v = mq_pop(t.a);
        if (v != i)
        {
            printf("test3 error 3\n");
            return;
        }
    }
    if (mq_len(t.a) != 0)
    {
        printf("test3 error 4\n");
        return;
    }
    mq_unmake(t.a);
    printf("test3 passed!\n");
}

void mq_test()
{
    test0();
    test1();
    test2();
    test3();
}
