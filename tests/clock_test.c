/**
 * @brief 时钟 API 行为测试（tests/clock_test.c）
 * @note  覆盖 thread.h 所有涉时 API 的超时精度与提前唤醒行为，
 *        并自检 sema_wait_time 的时钟口径分支：
 *          - glibc>=2.30 且 _GNU_SOURCE -> sem_clockwait(CLOCK_MONOTONIC)
 *            （免疫系统时间阶跃：NTP 校正/手动改时/休眠恢复）
 *          - 其余（musl/macOS/老 glibc/未定义 _GNU_SOURCE）
 *            -> sem_timedwait(CLOCK_REALTIME)
 *        计时一律用 CLOCK_MONOTONIC（与被测口径无关的第三方尺）。
 *        复测（两种口径都要跑，SRC=src 下全部 .c）：
 *          SRC=$(find src -name '*.c' | tr '\n' ' ')
 *          gcc -O2 -Iinclude $SRC tests/clock_test.c -o ct -lpthread && ./ct
 *          gcc -O2 -D_GNU_SOURCE -Iinclude $SRC tests/clock_test.c -o ct -lpthread && ./ct
 *        全过打印 CLOCK-OK 返回 0；失败行以 "clock error:" 开头返回 1。
 */
#include <stdio.h>
#include "thread.h"

#if defined(_WIN32)
#define CLOCK_API_LABEL "win32(relative timeout)"
#define MONO_MS() ((double)GetTickCount64())
#elif defined(__GLIBC__) && defined(_GNU_SOURCE) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30))
#define CLOCK_API_LABEL "sem_clockwait/CLOCK_MONOTONIC"
#include <time.h>
static double MONO_MS(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
#else
#define CLOCK_API_LABEL "sem_timedwait/CLOCK_REALTIME"
#include <time.h>
static double MONO_MS(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
#endif

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("clock error: %s (line %d)\n", #cond, __LINE__); failures++; } } while (0)

static Sema g_sema;
static Mutex g_mtx;
static Cond g_cv;
static int g_flag;

static TINT sema_poster(void *a)
{
    (void)a;
    thread_sleep(100);
    sema_post(&g_sema);
    return 0;
}

static TINT cond_poster(void *a)
{
    (void)a;
    thread_sleep(100);
    mutex_lock(&g_mtx);
    g_flag = 1;
    cond_post(&g_cv);
    mutex_unlock(&g_mtx);
    return 0;
}

int main(void)
{
    int rc;
    double t0, dt;

    printf("clock-api: %s\n", CLOCK_API_LABEL);

    /* T1: sema_wait_time 纯超时精度（300ms 上限无人唤醒，容忍 [280,600)） */
    sema_create(&g_sema, 0);
    t0 = MONO_MS();
    sema_wait_time(&g_sema, 300, &rc);
    dt = MONO_MS() - t0;
    printf("T1 sema timeout  300ms -> %7.1fms rc=%d\n", dt, rc);
    CHECK(rc != 0 && dt >= 280 && dt < 600);

    /* T2: sema_wait_time 提前唤醒（100ms 后 post，500ms 上限，容忍 [90,300)） */
    {
        Thread p;
        thread_create(&p, sema_poster, 0);
        t0 = MONO_MS();
        sema_wait_time(&g_sema, 500, &rc);
        dt = MONO_MS() - t0;
        thread_join(p, 0);
    }
    printf("T2 sema woken    100ms -> %7.1fms rc=%d\n", dt, rc);
    CHECK(rc == 0 && dt >= 90 && dt < 300);

    /* T3: cond_wait_time 纯超时精度（200ms 上限无人唤醒，容忍 [180,600)） */
    mutex_create(&g_mtx);
    cond_create(&g_cv);
    mutex_lock(&g_mtx);
    t0 = MONO_MS();
    cond_wait_time(&g_cv, &g_mtx, 200, &rc);
    dt = MONO_MS() - t0;
    mutex_unlock(&g_mtx);
    printf("T3 cond timeout  200ms -> %7.1fms rc=%d\n", dt, rc);
    CHECK(rc != 0 && dt >= 180 && dt < 600);

    /* T4: cond_wait_time 提前唤醒（100ms 后 post，1000ms 上限，容忍 [90,500)） */
    g_flag = 0;
    {
        Thread p;
        thread_create(&p, cond_poster, 0);
        mutex_lock(&g_mtx);
        t0 = MONO_MS();
        cond_wait_time(&g_cv, &g_mtx, 1000, &rc);
        dt = MONO_MS() - t0;
        mutex_unlock(&g_mtx);
        thread_join(p, 0);
    }
    printf("T4 cond woken    100ms -> %7.1fms rc=%d\n", dt, rc);
    CHECK(rc == 0 && g_flag == 1 && dt >= 90 && dt < 500);

    /* T5: thread_sleep 精度（250ms，容忍 [230,600)） */
    t0 = MONO_MS();
    thread_sleep(250);
    dt = MONO_MS() - t0;
    printf("T5 sleep         250ms -> %7.1fms\n", dt);
    CHECK(dt >= 230 && dt < 600);

    /* T6: 1500ms 纯超时——tv_nsec 跨秒进位边界（F4 修复的回归哨兵） */
    t0 = MONO_MS();
    sema_wait_time(&g_sema, 1500, &rc);
    dt = MONO_MS() - t0;
    printf("T6 sema timeout 1500ms -> %7.1fms rc=%d\n", dt, rc);
    CHECK(rc != 0 && dt >= 1400 && dt < 2100);

    cond_destroy(&g_cv);
    mutex_destroy(&g_mtx);
    sema_destroy(&g_sema);
    if (failures == 0)
    {
        printf("CLOCK-OK\n");
        return 0;
    }
    printf("CLOCK-FAILED (%d)\n", failures);
    return 1;
}
