/**
 * @brief mq 多生产/多消费集成压测（tests/mq44.c）
 * @note  4 生产者 x 4 消费者，各 10000 个元素，容量 128（环形绕回）。
 *        该用例曾暴露 mq_pop 宏在无花括号循环体中 unlock 逃出循环的
 *        死锁缺陷（持锁跨轮 -> 唤醒全部空放 -> 生产者在 cond 上饿死），
 *        修复后必须全平台保持通过。
 *        契约：prod_sum=199980000 cons_sum=199980000 len=0 OK
 */
#include <stdio.h>
#include "mq.h"
#include "thread.h"

#define P 4
#define C 4
#define N 10000
#define CAP 128

static int *q;

static void *prod(void *a)
{
    (void)a;
    int s = 0;
    for (int i = 0; i < N; i++) { mq_push(q, i); s += i; }
    return (void *)(size_t)s;
}
static void *cons(void *a)
{
    (void)a;
    int s = 0;
    /* 花括号必须保留：MSVC 分支的 mq_pop 是两条语句形态，
       无花括号时 unlock 会逃出循环体导致持锁跨轮死锁 */
    for (int k = 0; k < N; k++) { s += mq_pop(q); }
    return (void *)(size_t)s;
}

int main(void)
{
    q = mq_make(int, CAP);
    Thread pt[P], ct[C];
    int ps = 0, cs = 0;
    for (int i = 0; i < P; i++) thread_create(&pt[i], prod, 0);
    for (int i = 0; i < C; i++) thread_create(&ct[i], cons, 0);
    for (int i = 0; i < P; i++) { TINT r; thread_join(pt[i], &r); ps += (int)r; }
    for (int i = 0; i < C; i++) { TINT r; thread_join(ct[i], &r); cs += (int)r; }
    size_t len = mq_len(q);
    int ok = (ps == 199980000 && cs == 199980000 && len == 0);
    printf("prod_sum=%d cons_sum=%d len=%zu %s\n", ps, cs, len, ok ? "OK" : "MISMATCH");
    mq_unmake(q);
    return ok ? 0 : 1;
}
