#include "queue.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define _AC_ALIGN(x, a) (((x) + (a) - 1) & ~((a) - 1))

void *_queue_make(size_t elementSize, size_t queueCap)
{
    if (!queueCap) queueCap = sizeof(size_t);
    Queue *q = malloc(elementSize * queueCap + sizeof(Queue));
    if (q) { q->capacity = queueCap; q->length = 0; q->start = 0; return q + 1; }
    return NULL;
}

void _queue_unmake(void *queue)
{
    free((Queue *)queue - 1);
}

size_t _queue_push(void **pQueue, void *queue, size_t elementSize, void *array2, size_t array2Size)
{
    Queue *q = (Queue *)queue - 1;
    if (q->capacity < q->length + array2Size)
    {
        size_t newCap = _AC_ALIGN((q->length + q->start + array2Size) * 2, sizeof(size_t));
        Queue *nq = (Queue *)realloc(q, newCap * elementSize + sizeof(Queue));
        if (!nq)
        {
            /* OOM：header 保持一致，宏把元素写到旧缓冲的合法槽位（本条丢弃） */
            printf("out of memory for queue realloc\n");
            return 0;
        }
        q = nq;
        size_t oldCap = q->capacity;
        q->capacity = newCap;
        *pQueue = queue = q + 1;
        /* 搬移环绕头段：尾段 [start, start+tailLen) 已由 realloc 原位保留，
         * 仅头段 [0, length-tailLen) 需挪到尾段之后（修复：非满环绕时旧代码
         * 按 start 全量拷到 length 偏移，会覆盖有效元素） */
        size_t tailLen = q->length < oldCap - q->start ? q->length : oldCap - q->start;
        if (q->length > tailLen)
            memcpy((char *)queue + elementSize * (q->start + tailLen), queue, elementSize * (q->length - tailLen));
    }
    size_t pos = q->start + q->length;
    if (pos >= q->capacity) pos -= q->capacity;
    if (array2 && array2Size)
    {
        /* 批量写跨物理末尾需分段（修复：原实现连续写 array2Size 个，
         * pos+array2Size 越过 capacity 时越界写堆外内存） */
        size_t first = q->capacity - pos;
        if (first > array2Size) first = array2Size;
        memcpy((char *)queue + elementSize * pos, array2, elementSize * first);
        if (array2Size > first)
            memcpy(queue, (const char *)array2 + elementSize * first, elementSize * (array2Size - first));
    }
    q->length += array2Size;
    return pos;
}

size_t _queue_pop(void *queue, size_t elementSize)
{
    Queue *q = (Queue *)queue - 1;
    if (!q->length) return 0;
    size_t idx = q->start;
    q->start++;
    if (q->start >= q->capacity) q->start -= q->capacity;
    q->length--;
    return idx;
}

static void test0()
{
    int *q = queue_make(int, 10);

    for (int i = 0; i < 10; i++) queue_push(q, i);
    if (queue_len(q) != 10) { printf("test0 error 1\n"); return; }

    for (int i = 0; i < 10; i++)
    {
        if (queue_pop(q) != i) { printf("test0 error 2\n"); return; }
    }
    if (queue_len(q) != 0) { printf("test0 error 3\n"); return; }

    queue_unmake(q);
    printf("test0 passed!\n");
}

static void test1()
{
    int *q = queue_make(int, 0);

    for (int i = 0; i < 1000; i++) queue_push(q, i);
    for (int i = 0; i < 500; i++)
    {
        if (queue_pop(q) != i) { printf("test1 error 1\n"); return; }
    }
    if (queue_len(q) != 500) { printf("test1 error 2\n"); return; }

    for (int i = 0; i < 500; i++)
    {
        if (queue_pop(q) != 500 + i) { printf("test1 error 3\n"); return; }
    }
    if (queue_len(q) != 0) { printf("test1 error 4\n"); return; }

    queue_unmake(q);
    printf("test1 passed!\n");
}

static void test2()
{
    int *q = queue_make(int, 0);

    for (int i = 0; i < 1000; i++) queue_push(q, i);
    if (queue_len(q) != 1000) { printf("test2 error 1\n"); return; }

    if (queue_peek(q) != 0) { printf("test2 error 2\n"); return; }
    if (queue_len(q) != 1000) { printf("test2 error 3\n"); return; }

    if (queue_pop(q) != 0) { printf("test2 error 4\n"); return; }
    if (queue_len(q) != 999) { printf("test2 error 5\n"); return; }

    if (queue_peek(q) != 1) { printf("test2 error 6\n"); return; }

    queue_clear(q);
    if (queue_len(q) != 0) { printf("test2 error 7\n"); return; }

    queue_unmake(q);
    printf("test2 passed!\n");
}

static void test3()
{
    typedef struct { Queue _header; int a[20]; } testFrom;
    testFrom t;
    queue_from(t.a);

    if (queue_cap(t.a) != 20) { printf("test3 error 1\n"); return; }
    if (queue_len(t.a) != 0) { printf("test3 error 2\n"); return; }

    for (int i = 0; i < 20; i++) queue_push(t.a, i);
    if (queue_len(t.a) != 20) { printf("test3 error 3\n"); return; }

    for (int i = 0; i < 20; i++)
    {
        if (queue_pop(t.a) != i) { printf("test3 error 4\n"); return; }
    }
    if (queue_len(t.a) != 0) { printf("test3 error 5\n"); return; }

    printf("test3 passed!\n");
}

void queue_test()
{
    test0(); test1(); test2(); test3();
}