#include "objpool.h"
#include <stdlib.h>
#include <stdio.h>
#include "thread.h"
typedef struct ObjPool {
    size_t capacity;
    Mutex mtx;
    Cond cond;
    size_t elemSize;
    void* buffer;
    size_t available;
    void* unused[]; /* 柔性数组，长度=capacity */
} ObjPool;

void* _objpool_make(size_t elemSize, void* buffer, int count) {
    if (!buffer || count < 1 || elemSize < 1) return NULL;

    ObjPool* pool = (ObjPool*)malloc(sizeof(ObjPool) + count * sizeof(void*));
    if (!pool) return NULL;

    mutex_create(&pool->mtx);
    cond_create(&pool->cond);
    pool->elemSize = elemSize;
    pool->capacity = (size_t)count;
    pool->buffer = buffer;
    pool->available = count;

    char* base = (char*)buffer;
    for (size_t i = 0; i < count; i++)
        pool->unused[i] = &base[i * elemSize];

    return pool;
}

void _objpool_destroy(void* pool) {
    if (!pool) return;
    cond_destroy(&((ObjPool*)pool)->cond);
    mutex_destroy(&((ObjPool*)pool)->mtx);
    free(pool);
}

void* _objpool_acquire(void* pool) {
    return _objpool_acquire_timed(pool, -1);
}

void* _objpool_acquire_timed(void* pool, int ms) {
    if (!pool) return NULL;
    ObjPool* p = (ObjPool*)pool;

    mutex_lock(&p->mtx);
    while (p->available == 0) {
        int ret;
        if (ms < 0) {
            cond_wait(&p->cond, &p->mtx);
        } else {
            cond_wait_time(&p->cond, &p->mtx, ms, &ret);
            if (ret) { mutex_unlock(&p->mtx); return NULL; }
        }
    }

    void* obj = p->unused[--p->available];
    mutex_unlock(&p->mtx);
    return obj;
}

void _objpool_release(void* pool, void* obj) {
    if (!pool || !obj) return;
    ObjPool* p = (ObjPool*)pool;

    mutex_lock(&p->mtx);
    if (p->available >= p->capacity) {
        /* double-release 防护：满槽时丢弃并报警，避免越界写坏堆 */
        mutex_unlock(&p->mtx);
        printf("objpool_release: pool full, object %p dropped\n", obj);
        return;
    }
    p->unused[p->available++] = obj;
    cond_post(&p->cond);
    mutex_unlock(&p->mtx);
}

size_t _objpool_available(void* pool) {
    if (!pool) return 0;
    return ((ObjPool*)pool)->available;
}

size_t _objpool_total(void* pool) {
    if (!pool) return 0;
    return ((ObjPool*)pool)->capacity;
}
