/**
 * @brief 白盒测试（tests/whitebox.c）
 * @note  断言各容器头结构（Array/Queue/Map/Mq 全公开）的内部不变量：
 *        环绕游标、静态头 outside 标记、增长语义、map 工作槽、池计数，
 *        以及宏形态哨兵（statement expression 版 mq_pop 无花括号循环）。
 *        复测：cmake --build build-rel && ctest -R whitebox --output-on-failure
 */
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include "map.h"
#include "queue.h"
#include "mq.h"
#include "array.h"
#include "objpool.h"
#include "thread.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("whitebox error: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

/* W1: mq_make 动态头初始字段 */
static void wb_mq_header(void)
{
    int *q = mq_make(int, 16);
    Mq *h = (Mq *)q - 1;
    CHECK(h->length == 0 && h->capacity == 16 && h->start == 0 && h->outside == 0);
    mq_unmake(q);
}

/* W2: mq_from 静态头 outside 标记 */
static void wb_mq_from_header(void)
{
    struct { Mq h; int buf[4]; } s;
    mq_from(s.buf);
    CHECK(((Mq *)s.buf - 1) == &s.h);
    CHECK(s.h.length == 0 && s.h.capacity == 4 && s.h.start == 0 && s.h.outside == 1);
    mq_unmake(s.buf);
}

/* W3: Mq 环绕游标——pop 推进 start，push 绕回低槽不越界 */
static void wb_mq_wrap(void)
{
    int *q = mq_make(int, 3);
    Mq *h = (Mq *)q - 1;
    for (int i = 0; i < 3; i++)
        mq_push(q, i);
    CHECK(h->length == 3 && h->start == 0);
    { /* MSVC 双语句形态：mq_pop 不能嵌 CHECK 条件，先赋值再断言（README 契约） */
        int v;
        v = mq_pop(q); CHECK(v == 0);
        v = mq_pop(q); CHECK(v == 1);
        CHECK(h->start == 2 && h->length == 1);
        mq_push(q, 30); /* 写槽 (start+length)%cap = (2+1)%3 = 0，绕回 */
        CHECK(h->length == 2 && h->start == 2 && h->start < h->capacity);
        v = mq_pop(q); CHECK(v == 2);
        v = mq_pop(q); CHECK(v == 30);
    }
    mq_unmake(q);
}

/* W4: Queue 环绕游标 */
static void wb_queue_wrap(void)
{
    int *q = queue_make(int, 4);
    Queue *h = (Queue *)q - 1;
    for (int i = 0; i < 3; i++)
        queue_push(q, i);
    CHECK(h->length == 3 && h->start == 0);
    CHECK(queue_pop(q) == 0);
    CHECK(queue_pop(q) == 1);
    CHECK(h->start == 2 && h->length == 1);
    queue_push(q, 30);
    queue_push(q, 31);
    CHECK(h->length == 3 && h->start == 2 && h->start < h->capacity);
    CHECK(queue_pop(q) == 2);
    CHECK(queue_pop(q) == 30);
    CHECK(queue_pop(q) == 31);
    CHECK(h->length == 0);
    queue_unmake(q);
}

/* W5: Array 头增长语义 */
static void wb_array_growth(void)
{
    int *a = array_make(int, 2, 4);
    Array *h = (Array *)a - 1;
    CHECK(h->capacity == 4 && h->length == 2); /* len>0 时容量取 cap 参数 */
    a[0] = 0;
    a[1] = 1;
    for (int i = 2; i < 6; i++)
        array_append(a, i);
    h = (Array *)a - 1; /* 扩容 realloc 可能搬家，旧头指针失效（库契约），重新抓取 */
    CHECK(h->length == 6);
    CHECK(h->capacity >= 6); /* 超出原容量后扩容，容量必须覆盖长度 */
    CHECK(a[5] == 5);
    array_unmake(a);
}

/* W6: Map 内部标记与工作槽 */
static void wb_map_internals(void)
{
    map(int, int) *mi = map_make(int, int);
    Map *hi = (Map *)mi - 1;
    CHECK(hi->_isStrKey == 0);   /* int 键不是字符串键 */
    CHECK(hi->length == 0);
    CHECK(map_is_entry(mi[map_cap(mi)]) == 0); /* 末槽 index==capacity 是宏用工作槽，不是数据槽 */
    map_add(mi, 1, 10);
    map_add(mi, 2, 20);
    CHECK(hi->length == 2 && hi->capacity > hi->length);
    CHECK(map_is_entry(mi[0]) != 0 && map_is_entry(mi[1]) != 0); /* 数据槽从 index 0 起顺序分配 */
    map_remove(mi, 1);
    CHECK(hi->length == 1);
    map_unmake(mi);

    map(const char *, int) *ms = map_make(const char *, int);
    CHECK(((Map *)ms - 1)->_isStrKey == 1); /* const char* 键识别为字符串 */
    map_add(ms, "alpha", 1);
    CHECK(map_get(ms, "alpha") == 1);
    map_unmake(ms);

    /* W6b: 满容量边界——有效槽是 0..cap-1（index==cap 是工作槽），
     * 填满到 len==cap 时 i<cap 遍历恰覆盖全部 entry */
    {
        map(int, int) *mf = map_make(int, int);
        size_t cap = map_cap(mf);
        for (size_t k = 0; k < cap; k++)
            map_add(mf, (int)k, (int)k);
        CHECK(map_len(mf) == cap && map_cap(mf) == cap);
        CHECK(map_is_entry(mf[0]) != 0);   /* 首槽 0 是数据槽 */
        CHECK(map_is_entry(mf[cap]) == 0); /* 末槽是工作槽 */
        size_t cnt = 0;
        for (size_t k = 0; k < map_cap(mf); k++)
            if (map_is_entry(mf[k])) cnt++;
        CHECK(cnt == map_len(mf));
        map_unmake(mf);
    }
}

/* W11: 集合统一头 Collection——array/queue/map 的 len/cap 通用访问与布局 */
static void wb_collection_header(void)
{
    /* header 尾部 16 字节 = {length, capacity}，紧邻数据（通用宏 len()/cap() 按此定位） */
    CHECK(offsetof(Array, length) == 0 && offsetof(Array, capacity) == sizeof(size_t));
    CHECK(offsetof(Queue, length) == sizeof(Queue) - 2 * sizeof(size_t));
    CHECK(offsetof(Queue, capacity) == sizeof(Queue) - sizeof(size_t));
    CHECK(offsetof(Map, length) == sizeof(Map) - 2 * sizeof(size_t));
    CHECK(offsetof(Map, capacity) == sizeof(Map) - sizeof(size_t));
    CHECK(sizeof(Array) == sizeof(Collection));

    int *a = array_make(int, 0, 0);
    array_append(a, 1);
    CHECK(len(a) == 1 && array_len(a) == len(a));
    CHECK(cap(a) >= 1 && cap(a) == array_cap(a));
    array_unmake(a);

    int *q = queue_make(int, 4);
    queue_push(q, 9);
    CHECK(len(q) == 1 && queue_len(q) == len(q));
    CHECK(cap(q) == 4 && queue_cap(q) == cap(q));
    queue_unmake(q);

    map(int, int) *m = map_make(int, int);
    map_add(m, 5, 50);
    CHECK(len(m) == 1 && map_len(m) == len(m));
    CHECK(cap(m) == map_cap(m));
    map_unmake(m);
}

/* W7: objpool 计数一致性 */
static void wb_objpool_counts(void)
{
    int buf[8];
    void *pool = objpool_make(int, buf, 8);
    void *got[8];
    for (int i = 0; i < 8; i++)
        got[i] = objpool_acquire(pool);
    CHECK(objpool_available(pool) == 0);
    objpool_release(pool, got[3]);
    objpool_release(pool, got[5]);
    CHECK(objpool_available(pool) == 2);
    CHECK(objpool_total(pool) == 8);
    objpool_destroy(pool);
}

#if !defined(_MSC_VER) || defined(__clang__)
/* W8: statement expression 版 mq_pop 无花括号循环哨兵
   （mq44 死锁缺陷的语义级回归；MSVC 双语句形态不支持，跳过） */
static void wb_mq_pop_unbraced(void)
{
    /* 容量必须 >= 推送数：mq 是阻塞队列，单线程推满会阻塞在无消费者的满队列 */
    int *q = mq_make(int, 16);
    int s = 0;
    for (int i = 0; i < 10; i++)
        mq_push(q, i);
    for (int i = 0; i < 10; i++)
        s += mq_pop(q);
    CHECK(s == 45);
    CHECK(mq_len(q) == 0);
    mq_unmake(q);
}
#endif

/* W9: 递归锁——同线程重复加锁不死锁 */
static void wb_mutex_recursive(void)
{
    Mutex m;
    mutex_create(&m);
    mutex_lock(&m);
    mutex_lock(&m);
    mutex_unlock(&m);
    mutex_unlock(&m);
    CHECK(mutex_trylock(&m) != 0);
    mutex_unlock(&m);
    mutex_destroy(&m);
}

/* W10: cond_broadcast 全员唤醒 */
static Mutex g_mtx;
static Cond g_cv;
static int g_waiting, g_go, g_done;

static TINT waiter(void *a)
{
    (void)a;
    mutex_lock(&g_mtx);
    g_waiting++;
    while (!g_go)
        cond_wait(&g_cv, &g_mtx);
    g_done++;
    mutex_unlock(&g_mtx);
    return 0;
}

static void wb_cond_broadcast(void)
{
    Thread t[3];
    mutex_create(&g_mtx);
    cond_create(&g_cv);
    g_waiting = g_go = g_done = 0;
    for (int i = 0; i < 3; i++)
        thread_create(&t[i], waiter, 0);
    for (int i = 0; i < 500 && g_waiting < 3; i++)
        thread_sleep(2);
    mutex_lock(&g_mtx);
    g_go = 1;
    cond_broadcast(&g_cv);
    mutex_unlock(&g_mtx);
    for (int i = 0; i < 3; i++)
        thread_join(t[i], 0);
    CHECK(g_done == 3); /* 三个等待者全部被广播唤醒 */
    cond_destroy(&g_cv);
    mutex_destroy(&g_mtx);
}

int main(void)
{
    wb_mq_header();
    wb_mq_from_header();
    wb_mq_wrap();
    wb_queue_wrap();
    wb_array_growth();
    wb_map_internals();
    wb_collection_header();
    wb_objpool_counts();
#if !defined(_MSC_VER) || defined(__clang__)
    wb_mq_pop_unbraced();
#endif
    wb_mutex_recursive();
    wb_cond_broadcast();
    if (failures == 0)
    {
        printf("WHITEBOX-OK\n");
        return 0;
    }
    printf("WHITEBOX-FAILED (%d)\n", failures);
    return 1;
}
