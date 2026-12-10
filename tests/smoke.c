/**
 * @brief 冒烟测试（tests/smoke.c）
 * @note  每个组件一条最小正向工作流：make -> 基本操作 -> 断言 -> unmake。
 *        目标：任何一次代码改动后，一条命令确认"库整体仍能跑"。
 *        运行 <1s，无外部依赖；全过打印 SMOKE-OK 返回 0。
 *        复测：cmake --build build-rel && ctest -R smoke --output-on-failure
 *              （或直接运行 build-rel/tests/smoke）
 */
#include <stdio.h>
#include "map.h"
#include "queue.h"
#include "mq.h"
#include "array.h"
#include "objpool.h"
#include "thread.h"
#include "log.h"
#include "codetime.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("smoke error: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

static void smoke_map(void)
{
    map(int, int) *m = map_make(int, int);
    CHECK(m != NULL);
    CHECK(map_add(m, 1, 100) != 0);
    CHECK(map_add(m, 2, 200) != 0);
    CHECK(map_len(m) == 2);
    CHECK(map_get(m, 1) == 100);
    CHECK(map_get(m, 2) == 200);
    CHECK(map_remove(m, 1) != 0);
    CHECK(map_len(m) == 1);
    map_unmake(m);
}

static void smoke_queue(void)
{
    int *q = queue_make(int, 8);
    CHECK(q != NULL);
    for (int i = 0; i < 8; i++)
        queue_push(q, i);
    CHECK(queue_len(q) == 8);
    CHECK(queue_peek(q) == 0);
    for (int i = 0; i < 8; i++)
        CHECK(queue_pop(q) == i);
    CHECK(queue_len(q) == 0);
    queue_unmake(q);
}

static void smoke_mq(void)
{
    int *q = mq_make(int, 8);
    CHECK(q != NULL);
    CHECK(mq_len(q) == 0 && mq_cap(q) == 8);
    for (int i = 0; i < 8; i++)
        mq_push(q, i);
    CHECK(mq_len(q) == 8);
    for (int i = 0; i < 8; i++) {
        int v = mq_pop(q); /* MSVC 双语句形态：先赋值再 CHECK（README 契约） */
        CHECK(v == i);
    }
    CHECK(mq_len(q) == 0);
    mq_unmake(q);
}

static void smoke_array(void)
{
    int *a = array_make(int, 0, 4);
    CHECK(a != NULL);
    for (int i = 0; i < 10; i++)
        array_append(a, i);
    CHECK(array_len(a) == 10);
    CHECK(a[3] == 3 && a[9] == 9);
    array_remove_at(a, 2);
    CHECK(array_len(a) == 9 && a[2] == 3);
    array_unmake(a);
}

typedef struct { int x; } Obj;
static void smoke_objpool(void)
{
    Obj buf[8];
    void *pool = objpool_make(Obj, buf, 8);
    CHECK(pool != NULL);
    CHECK(objpool_total(pool) == 8);
    CHECK(objpool_available(pool) == 8);
    Obj *o1 = objpool_acquire(pool);
    Obj *o2 = objpool_acquire(pool);
    CHECK(o1 != NULL && o2 != NULL && o1 != o2);
    CHECK(objpool_available(pool) == 6);
    objpool_release(pool, o1);
    objpool_release(pool, o2);
    CHECK(objpool_available(pool) == 8);
    objpool_destroy(pool);
}

static TINT smoke_thread_fn(void *arg)
{
    (void)arg;
    return 42;
}

static void smoke_thread(void)
{
    Thread t;
    CHECK(thread_create(&t, smoke_thread_fn, 0) == 0);
    TINT r = 0;
    thread_join(t, &r);
    CHECK(r == 42);
}

static void smoke_log(void)
{
    /* 只验证 API 全链路不崩（写文件由 writeThread 异步完成，
       尾部缓冲由 atexit 兜底；文件内容断言在集成用例 log_conc 中做） */
    LOG_CONFIG("./smoke-log/", 64 * 1024, 4, "info");
    LOG_INFO("smoke log line");
    LOG_WARN("smoke warn line");
}

static void smoke_codetime(void)
{
    RangeCodeTime rct;
    rangeCodeTime_reset(&rct);
    rangeCodeTime_begin(&rct);
    thread_sleep(5);
    rangeCodeTime_end(&rct, "smoke");
    CHECK(rct.time >= 0.004); /* 秒单位，sleep(5ms) 实测 ~0.005s */
}

int main(void)
{
    smoke_map();
    smoke_queue();
    smoke_mq();
    smoke_array();
    smoke_objpool();
    smoke_thread();
    smoke_log();
    smoke_codetime();
    if (failures == 0)
    {
        printf("SMOKE-OK\n");
        return 0;
    }
    printf("SMOKE-FAILED (%d)\n", failures);
    return 1;
}
