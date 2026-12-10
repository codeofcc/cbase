/*
 * step_test.c — 时钟阶跃注入测试（非功能）
 *
 * 验证 thread.h 超时 API 对系统墙钟（CLOCK_REALTIME）阶跃的免疫性。
 * 需要 root/CAP_SYS_TIME：测试中用 clock_settime 把系统时钟前拨 120s。
 *
 * 原理：等待线程发起 2000ms 超时等待；主线程 200ms 后把墙钟前拨 +120s。
 *   - MONOTONIC 口径：期限按单调钟计算，阶跃无影响 → 仍在 ~2000ms 返回。
 *   - REALTIME 口径：绝对期限被阶跃"顶进过去" → ~200ms 假超时提前返回。
 * 两种编译口径各验一份（与 clock_test 一致），SRC 用 find 展开避免字面通配：
 *   MONOTONIC 侧： SRC=$(find src -name '*.c'); gcc -O2 -D_GNU_SOURCE -Iinclude $SRC tests/step_test.c -o step_gnu -lpthread && sudo ./step_gnu
 *   REALTIME 侧： SRC=$(find src -name '*.c'); gcc -O2 -Iinclude $SRC tests/step_test.c -o step_def -lpthread && sudo ./step_def
 * （修复后 Linux 默认编译也走 MONOTONIC：cond 挂 CLOCK_MONOTONIC；sema 无
 *   _GNU_SOURCE 时仍是 REALTIME——该项在默认编译下预期提前返回，作对照。）
 *
 * 全过打 STEP-OK 返 0；失败行以 "step error:" 开头返 1；非 root 跳过返 2。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "thread.h"
#include "objpool.h"

static long ms_between(const struct timespec *a, const struct timespec *b) {
    return (b->tv_sec - a->tv_sec) * 1000L + (b->tv_nsec - a->tv_nsec) / 1000000L;
}

static int g_bumped_total_ms = 0;

static void bump_clock(int sec) {
    struct timespec w;
    clock_gettime(CLOCK_REALTIME, &w);
    w.tv_sec += sec;
    if (clock_settime(CLOCK_REALTIME, &w) != 0) {
        printf("step error: clock_settime failed (need root)\n");
        exit(1);
    }
    g_bumped_total_ms += sec * 1000;
}

static void restore_clock(void) {
    if (g_bumped_total_ms > 0) bump_clock(-g_bumped_total_ms / 1000);
}

#if defined(__GLIBC__) && defined(_GNU_SOURCE) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30))
#define BRANCH_LABEL "sem:MONOTONIC"
#else
#define BRANCH_LABEL "sem:REALTIME"
#endif
#ifdef CBASE_COND_MONOTONIC
#define COND_LABEL "cond:MONOTONIC"
#else
#define COND_LABEL "cond:REALTIME"
#endif

typedef struct { Sema *sem; long dt; } SemArg;
static void *sem_waiter(void *p) {
    struct timespec t0, t1;
    SemArg *a = (SemArg *)p;
    int ret = -99;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    sema_wait_time(a->sem, 2000, &ret);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    a->dt = ms_between(&t0, &t1);
    return NULL;
}

typedef struct { Cond *cv; Mutex *mtx; long dt; } CondArg;
static void *cond_waiter(void *p) {
    struct timespec t0, t1;
    CondArg *a = (CondArg *)p;
    int ret = -99;
    mutex_lock(a->mtx);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    cond_wait_time(a->cv, a->mtx, 2000, &ret);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    a->dt = ms_between(&t0, &t1);
    mutex_unlock(a->mtx);
    return NULL;
}

static int failures = 0;
/* mono 分支：阶跃免疫，期限应仍是 ~2000ms；realtime 分支：墙钟被顶进
 * 过去，应提前返回（<1200ms）——这是修复前所有 Linux 超时 API 的通病。 */
static void check_dt(const char *name, long dt, int expect_mono) {
    int ok = expect_mono ? (dt >= 1600 && dt <= 2600) : (dt < 1200);
    printf("%-28s dt=%ldms  %s\n", name, dt, ok ? "OK" : "FAIL");
    if (!ok) failures++;
}

int main(void) {
    if (geteuid() != 0) {
        printf("need root (clock_settime), skipped\n");
        return 2;
    }
    printf("branch: %s / %s\n", BRANCH_LABEL, COND_LABEL);
    int sem_is_mono = strcmp(BRANCH_LABEL, "sem:MONOTONIC") == 0;
    int cond_is_mono = strcmp(COND_LABEL, "cond:MONOTONIC") == 0;

    /* S1: sema_wait_time 在墙钟 +120s 阶跃中的表现 */
    {
        Sema sem; sema_create(&sem, 0);
        SemArg arg = { &sem, 0 };
        Thread tid;
        thread_create(&tid, sem_waiter, &arg);
        thread_sleep(200);
        bump_clock(120);
        thread_join(tid, NULL);
        check_dt("S1 sema_wait_time", arg.dt, sem_is_mono);
        sema_destroy(&sem);
    }

    /* S2: cond_wait_time 在墙钟 +120s 阶跃中的表现 */
    {
        Cond cv; Mutex mtx;
        cond_create(&cv); mutex_create(&mtx);
        CondArg arg = { &cv, &mtx, 0 };
        Thread tid;
        thread_create(&tid, cond_waiter, &arg);
        thread_sleep(200);
        bump_clock(120);
        thread_join(tid, NULL);
        check_dt("S2 cond_wait_time", arg.dt, cond_is_mono);
        cond_destroy(&cv); mutex_destroy(&mtx);
    }

    /* S3: objpool_acquire_timed（内部走 cond_wait_time）空池 2000ms */
    {
        int slots[16];
        void *pool = objpool_make(int, slots, 16);
        struct timespec t0, t1;
        for (int i = 0; i < 16; i++) objpool_acquire(pool); /* 抽干池才进等待 */
        thread_sleep(100);
        clock_gettime(CLOCK_MONOTONIC, &t0);
        bump_clock(120);
        void *obj = objpool_acquire_timed(pool, 2000);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long dt = ms_between(&t0, &t1);
        if (obj) { printf("step error: S3 unexpected acquire\n"); failures++; }
        else check_dt("S3 objpool_acquire_timed", dt, cond_is_mono);
        objpool_destroy(pool);
    }

    restore_clock();
    if (failures == 0) { printf("STEP-OK\n"); return 0; }
    printf("step error: %d failure(s)\n", failures);
    return 1;
}
