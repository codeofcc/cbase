/**
 * @brief 非功能基准（tests/bench.c）
 * @note  产出跨版本可比的性能基线，结果人工追加入 bench/history.csv。
 *        计时一律 CLOCK_MONOTONIC；各项操作量固定，输出 TSV：
 *          name<tab>ops<tab>ops_s
 *        复测：cmake --build build-rel --target bench && ./build-rel/bench
 *        注意：bench 不进 ctest（数值随负载波动，不判通过/失败）。
 */
#include <stdio.h>
#include <time.h>
#include "map.h"
#include "queue.h"
#include "mq.h"
#include "array.h"
#include "objpool.h"
#include "thread.h"

#define N_MQ   1000000 /* mq 总元素 */
#define N_MAP  100000  /* map add 数 */
#define N_GET  1000000 /* map get 数 */
#define N_SEQ  1000000 /* queue/array/objpool 单线程操作数 */
#define N_PING 100000  /* sema 往返次数 */

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void report(const char *name, long ops, double ms)
{
    printf("%s\t%ld\t%.0f\n", name, ops, ops * 1000.0 / ms);
}

/* ---------- mq 生产者/消费者 ---------- */
static Sema g_done;
static int *g_q;
static long g_per; /* 每生产者元素数 */
static TINT producer(void *a)
{
    (void)a;
    for (long i = 0; i < g_per; i++)
        mq_push(g_q, (int)i);
    return 0;
}
static TINT consumer(void *a)
{
    (void)a;
    long s = 0;
    for (long i = 0; i < g_per; i++)
        s += mq_pop(g_q);
    sema_post(&g_done);
    return 0;
}

static void bench_mq(int np)
{
    Thread p[4], c[4];
    g_q = mq_make(int, 1024);
    g_per = N_MQ / np;
    sema_create(&g_done, 0);
    double t0 = now_ms();
    for (int i = 0; i < np; i++)
    {
        thread_create(&p[i], producer, 0);
        thread_create(&c[i], consumer, 0);
    }
    for (int i = 0; i < np; i++)
        sema_wait(&g_done);
    double dt = now_ms() - t0;
    for (int i = 0; i < np; i++)
    {
        thread_join(p[i], 0);
        thread_join(c[i], 0);
    }
    sema_destroy(&g_done);
    mq_unmake(g_q);
    char name[32];
    snprintf(name, sizeof(name), "mq_%dp%dc", np, np);
    report(name, N_MQ, dt);
}

/* ---------- map ---------- */
static void bench_map(void)
{
    map(int, int) *m = map_make(int, int);
    double t0 = now_ms();
    for (int i = 0; i < N_MAP; i++)
        map_add(m, i, i);
    report("map_add", N_MAP, now_ms() - t0);
    t0 = now_ms();
    long s = 0;
    for (int r = 0; r < N_GET / N_MAP; r++)
        for (int i = 0; i < N_MAP; i++)
            s += map_get(m, i);
    report("map_get", N_GET, now_ms() - t0);
    (void)s;
    map_unmake(m);
}

/* ---------- queue（单线程，容量足够不扩容） ---------- */
static void bench_queue(void)
{
    int *q = queue_make(int, 1 << 21);
    double t0 = now_ms();
    for (int i = 0; i < N_SEQ; i++)
        queue_push(q, i);
    for (int i = 0; i < N_SEQ; i++)
        queue_pop(q);
    report("queue_pushpop", N_SEQ * 2, now_ms() - t0);
    queue_unmake(q);
}

/* ---------- array ---------- */
static void bench_array(void)
{
    int *a = array_make(int, 0, 1024);
    double t0 = now_ms();
    for (int i = 0; i < N_SEQ; i++)
        array_append(a, i);
    report("array_append", N_SEQ, now_ms() - t0);
    array_unmake(a);
}

/* ---------- objpool ---------- */
static void bench_objpool(void)
{
    int buf[1024];
    void *pool = objpool_make(int, buf, 1024);
    double t0 = now_ms();
    for (int i = 0; i < N_SEQ; i++)
        objpool_release(pool, objpool_acquire(pool));
    report("objpool_acqrel", N_SEQ, now_ms() - t0);
    objpool_destroy(pool);
}

/* ---------- sema 往返（生产者 post，主线程 wait） ---------- */
static Sema g_ping;
static TINT pinger(void *a)
{
    (void)a;
    for (int i = 0; i < N_PING; i++)
        sema_post(&g_ping);
    return 0;
}
static void bench_sema(void)
{
    sema_create(&g_ping, 0);
    Thread p;
    double t0 = now_ms();
    thread_create(&p, pinger, 0);
    for (int i = 0; i < N_PING; i++)
        sema_wait(&g_ping);
    double dt = now_ms() - t0;
    thread_join(p, 0);
    sema_destroy(&g_ping);
    report("sema_roundtrip", N_PING, dt);
}

int main(void)
{
    printf("name\tops\tops_s\n");
    bench_mq(1);
    bench_mq(4);
    bench_map();
    bench_queue();
    bench_array();
    bench_objpool();
    bench_sema();
    return 0;
}
