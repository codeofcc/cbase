#include <stdio.h>
#include "map.h"
#include "mq.h"
#include "queue.h"
#include "array.h"
#include "thread.h"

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

int main(void)
{
    map_test();
    mq_test();
    queue_test();
    array_test();
    thread_test();
    printf("cbase tests done\n");
    return 0;
}
