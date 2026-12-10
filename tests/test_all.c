#include <stdio.h>
#include "map.h"
#include "mq.h"
#include "queue.h"
#include "array.h"
#include "thread.h"
#include "objpool.h"
#include "codetime.h"

/* thread 模块基本面：v1.0.1 前该模块无测试入口（sema_trywait 的 pthread
 * 双重取址 bug 因此漏网），此处覆盖 sema/mutex 最小语义面 */
static void thread_test(void)
{
    Sema s;
    if (sema_create(&s, 0) != 0) { printf("thread_test error 1\n"); return; }
    sema_post(&s);
    if (sema_trywait(&s) != 1) { printf("thread_test error 2\n"); return; } /* 有资源：应成功 */
    if (sema_trywait(&s) != 0) { printf("thread_test error 3\n"); return; }  /* 无资源：应失败 */
    sema_destroy(&s);

    Mutex m; /* trylock + 递归加锁（Win32 CRITICAL_SECTION / pthread PTHREAD_MUTEX_RECURSIVE 均递归） */
    mutex_create(&m);
    if (mutex_trylock(&m) != 1) { printf("thread_test error 4\n"); return; }
    mutex_lock(&m);
    mutex_unlock(&m);
    mutex_unlock(&m);
    mutex_destroy(&m);

    printf("thread_test passed!\n");
}

/* v1.0.3 回归：sema_wait_time 的 timespec 进位（修复前 tv_nsec 溢出时
 * sem_clockwait/sem_timedwait 收到非法 timespec，直接 EINVAL 立即返回）。
 * 空信号量上 wait_time(300ms) 实测耗时应接近 300ms；连测 3 次全部达标 */
static void thread_time_test(void)
{
    Sema s;
    if (sema_create(&s, 0) != 0) { printf("thread_time_test error 1\n"); return; }
    RangeCodeTime t;
    rangeCodeTime_reset(&t);
    for (int i = 0; i < 3; i++)
    {
        int ret = -1;
        rangeCodeTime_begin(&t);
        sema_wait_time(&s, 300, &ret);
        rangeCodeTime_end(&t, NULL);
        if (ret == 0) { printf("thread_time_test error 2\n"); sema_destroy(&s); return; } /* 空信号量不应成功 */
        if (t.time < 0.25) { printf("thread_time_test error 3 (waited %.3fs)\n", t.time); sema_destroy(&s); return; }
    }
    sema_destroy(&s);
    printf("thread_time_test passed!\n");
}

/* v1.0.3 回归：queue 非满环绕扩容数据完整性（修复前头段按 start 全量拷到
 * length 偏移，覆盖有效元素）。cap=10 → push6/pop3 → extend5 触发扩容 */
static void queue_wrap_grow_test(void)
{
    int *q = queue_make(int, 10);
    for (int i = 0; i < 6; i++) queue_push(q, i);
    for (int i = 0; i < 3; i++) queue_pop(q); /* start=3, length=3，元素 [3,4,5] */
    int ext[5] = { 100, 101, 102, 103, 104 };
    queue_extend(q, ext, 5); /* cap 10 < 3+5 → 扩容 */
    int expect[8] = { 3, 4, 5, 100, 101, 102, 103, 104 };
    for (int i = 0; i < 8; i++)
    {
        if (queue_pop(q) != expect[i]) { printf("queue_wrap_grow_test error 1 (i=%d)\n", i); queue_unmake(q); return; }
    }
    if (queue_len(q) != 0) { printf("queue_wrap_grow_test error 2\n"); queue_unmake(q); return; }
    queue_unmake(q);
    printf("queue_wrap_grow_test passed!\n");
}

/* v1.0.3 回归：mq_pop 整句赋值语义（修复前宏体内分号使 unlock 悬空为独立
 * 语句；现锁定语义：只能整句使用，元素在解锁前读取）。三元等子表达式
 * 上下文在当前宏形态下编译报错，属预期防护 */
static void mq_pop_expr_test(void)
{
    int *q = mq_make(int, 4);
    mq_push(q, 7);
    mq_push(q, 9);
    int v = mq_pop(q); /* 整句赋值：值 = 锁内读出的元素 */
    if (v != 7) { printf("mq_pop_expr_test error 1 (v=%d)\n", v); mq_unmake(q); return; }
    int w = mq_pop(q);
    if (w != 9) { printf("mq_pop_expr_test error 2 (w=%d)\n", w); mq_unmake(q); return; }
    mq_unmake(q);
    printf("mq_pop_expr_test passed!\n");
}

/* v1.0.3 回归：objpool release 溢出防护（修复前 available 越过 capacity
 * 越界写柔性数组，ASan 可抓堆溢出）。同对象未满时重复释放属调用方错误，
 * O(1) 语义下不做查重，仅保证 available 永不越过 capacity */
static void objpool_double_release_test(void)
{
    int slots[4];
    void *pool = objpool_make(int, slots, 4);
    if (!pool) { printf("objpool_double_release_test error 1\n"); return; }
    void *objs[4];
    for (int i = 0; i < 4; i++)
    {
        objs[i] = objpool_acquire(pool);
        if (!objs[i]) { printf("objpool_double_release_test error 2 (i=%d)\n", i); objpool_destroy(pool); return; }
    }
    for (int i = 0; i < 4; i++) objpool_release(pool, objs[i]);
    if (objpool_available(pool) != 4) { printf("objpool_double_release_test error 3\n"); objpool_destroy(pool); return; }
    objpool_release(pool, objs[0]); /* 池已满：第 5 次 release 应被丢弃而非越界写 */
    if (objpool_available(pool) != 4) { printf("objpool_double_release_test error 4 (avail=%zu)\n", objpool_available(pool)); objpool_destroy(pool); return; }
    objpool_destroy(pool);
    printf("objpool_double_release_test passed!\n");
}

int main(void)
{
    map_test();
    mq_test();
    queue_test();
    array_test();
    thread_test();
    thread_time_test();
    queue_wrap_grow_test();
    mq_pop_expr_test();
    objpool_double_release_test();
    printf("cbase tests done\n");
    return 0;
}
