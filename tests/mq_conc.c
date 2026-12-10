/* mq 并发压测：1 生产者 push 40000 个递增 int，1 消费者阻塞 pop，
 * 双方各自求和比对。期望输出：
 *   prod_sum=799980000 cons_sum=799980000 count=40000 len=0 OK
 * 覆盖面：mq_push/mq_pop 宏展开后的锁配对、cond 唤醒、环形下标推进 */
#include <stdio.h>
#include "mq.h"
#include "thread.h"

#define N 40000
#define CAP 1024

static void *producer(void *arg)
{
    int *q = (int *)arg;
    int sum = 0;
    for (int i = 0; i < N; i++)
    {
        mq_push(q, i);
        sum += i;
    }
    return (void *)(size_t)sum;
}

static void *consumer(void *arg)
{
    int *q = (int *)arg;
    int sum = 0;
    for (int count = 0; count < N; count++)
    {
        int v = mq_pop(q);
        sum += v;
    }
    return (void *)(size_t)sum;
}

int main(void)
{
    int *q = mq_make(int, CAP);
    if (!q) { printf("mq_make failed\n"); return 1; }
    TINT prod_sum = 0, cons_sum = 0;
    Thread p, c;
    if (thread_create(&p, producer, q) != 0) { printf("producer create failed\n"); return 1; }
    if (thread_create(&c, consumer, q) != 0) { printf("consumer create failed\n"); return 1; }
    thread_join(p, &prod_sum);
    thread_join(c, &cons_sum);
    size_t len = mq_len(q);
    printf("prod_sum=%d cons_sum=%d count=%d len=%zu %s\n",
           (int)prod_sum, (int)cons_sum, N, len,
           (prod_sum == 799980000 && cons_sum == 799980000 && len == 0) ? "OK" : "MISMATCH");
    mq_unmake(q);
    return 0;
}
