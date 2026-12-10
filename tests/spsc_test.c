/* spsc_test.c：SPSC 无锁环形缓冲单元+并发测试。输出 SPSC-OK / SPSC-FAIL n，rc=0 全过。
 * 覆盖面：make/from/STATIC 三种构造、满/空边界（容量 N 实存 N-1）、批量与零拷贝、
 * 跨数组尾部拒绝、reset、next_pow2、非算术元素泛型、双线程 seq 校验压测
 * （拷贝逐条 + 零拷贝块状随机块长，两侧独立 LCG，天然覆盖跨界失败路径）。 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "spsc.h"
#include "thread.h"

static int g_fail = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } } while (0)

typedef struct { int a; double b; } Pair;

static void test_basic(void)
{
    int *q = (int *)spsc_make(int, 8);
    CHECK(q != NULL, "spsc_make");
    CHECK(spsc_cap(q) == 8, "cap");
    CHECK(spsc_empty(q) && spsc_len(q) == 0, "new queue empty");
    CHECK(spsc_space(q) == 7, "space = cap-1 (one reserved slot)");

    int v;
    int overflow = 99;
    CHECK(!spsc_pop(q, v), "pop empty -> 0");
    for (int i = 0; i < 7; i++)
        CHECK(spsc_push(q, i), "push until full");
    CHECK(!spsc_push(q, overflow), "push full -> 0");
    CHECK(spsc_full(q) && spsc_len(q) == 7, "full at cap-1");
    for (int i = 0; i < 7; i++)
    {
        CHECK(spsc_pop(q, v), "pop");
        CHECK(v == i, "fifo order");
    }
    CHECK(spsc_empty(q), "drained");

    for (int i = 0; i < 2 * 8; i++) /* 交错轮转，序号越过容量多次 */
    {
        CHECK(spsc_push(q, i), "rotation push");
        CHECK(spsc_pop(q, v) && v == i, "rotation pop order");
    }

    spsc_reset(q);
    CHECK(spsc_empty(q) && spsc_len(q) == 0, "reset");
    spsc_unmake(q);
}

static void test_make_invalid(void)
{
    CHECK(spsc_make(int, 0) == NULL, "cap 0 rejected");
    CHECK(spsc_make(int, 3) == NULL, "cap 3 not pow2");
    CHECK(spsc_make(int, 6) == NULL, "cap 6 not pow2");
}

static void test_bulk(void)
{
    int *q = (int *)spsc_make(int, 16);
    int src[16], dst[16];
    for (int i = 0; i < 16; i++)
        src[i] = i * 3;

    CHECK(spsc_write(q, src, 10), "bulk write 10");
    CHECK(spsc_len(q) == 10, "len 10");
    CHECK(!spsc_write(q, src, 6), "write 6 with 5 free -> 0");
    CHECK(spsc_write(q, src, 5), "write 5 exactly fills");
    CHECK(spsc_full(q), "full after bulk");
    CHECK(spsc_read(q, dst, 10), "bulk read 10");
    for (int i = 0; i < 10; i++)
        CHECK(dst[i] == src[i], "bulk data");
    CHECK(spsc_read(q, dst, 5) && spsc_empty(q), "bulk read 5 drains");
    /* r=w=15（非 0）：reset 归零后整段写 12 不跨界 */
    spsc_reset(q);
    CHECK(spsc_write(q, src, 12), "bulk write 12 (reset)");
    CHECK(spsc_read(q, dst, 12) && spsc_empty(q), "bulk read 12");
    spsc_unmake(q);
}

static void test_wrap_reject(void)
{
    int *q = (int *)spsc_make(int, 16);
    int src[16], dst[16];
    /* 构造 w=15：write10 → w=10；write5 → w=15 */
    CHECK(spsc_write(q, src, 10) && spsc_write(q, src, 5), "fill to w=15");
    CHECK(spsc_read(q, dst, 10), "drain 10 (r=10)");
    /* 跨界：8 <= free(9) 但 15+8 > 16 → 拒绝 */
    CHECK(spsc_begin_write(q, 8) == NULL, "begin_write across tail -> NULL");
    CHECK(!spsc_write(q, src, 8), "write across tail -> 0");
    CHECK(spsc_write(q, src, 1), "write 1 fits before tail");
    CHECK(spsc_begin_write(q, 15) == NULL, "write 15 crossing -> NULL");
    CHECK(spsc_read(q, dst, 6), "read 6 (r=0)");
    /* 跨界读拒绝：重造跨尾数据段 [15]+[0..4]，r=15 */
    spsc_reset(q);
    CHECK(spsc_write(q, src, 15), "write 15 (w=15)");
    CHECK(spsc_read(q, dst, 15) && spsc_empty(q), "read 15 (r=15)");
    CHECK(spsc_write(q, src, 1) && spsc_write(q, src, 5), "write 1+5 (w=5)");
    CHECK(spsc_begin_read(q, 6) == NULL, "read across tail -> NULL");
    CHECK(!spsc_read(q, dst, 6), "read 6 across tail -> 0");
    CHECK(spsc_read(q, dst, 1), "read 1 at tail (r=0)");
    CHECK(spsc_read(q, dst, 5) && spsc_empty(q), "read 5 drains (r=5)");
    spsc_unmake(q);
}

static void test_zero_copy(void)
{
    int *q = (int *)spsc_make(int, 16);
    int *w = spsc_begin_write(q, 8);
    CHECK(w != NULL, "begin_write 8");
    for (int i = 0; i < 8; i++)
        w[i] = 100 + i;
    spsc_end_write(q, 8);
    CHECK(spsc_len(q) == 8, "len after end_write");

    const int *r = spsc_begin_read(q, 8);
    CHECK(r != NULL, "begin_read 8");
    for (int i = 0; i < 8; i++)
        CHECK(r[i] == 100 + i, "zero-copy data");
    spsc_end_read(q, 8);
    CHECK(spsc_empty(q), "empty after end_read");
    spsc_unmake(q);
}

SPSC_STATIC(g_static_q, int, 32);
static struct { Spsc hdr; float buf[64]; } g_man;

static void test_static(void)
{
    CHECK(spsc_cap(g_static_q.buf) == 32, "SPSC_STATIC cap");
    int v;
    int seven = 7;
    CHECK(spsc_push(g_static_q.buf, seven), "static push");
    CHECK(spsc_pop(g_static_q.buf, v) && v == 7, "static pop");
}

static void test_from(void)
{
    spsc_from(g_man.buf);
    CHECK(spsc_cap(g_man.buf) == 64, "spsc_from cap");
    float f = 0;
    float in = 1.5f;
    CHECK(spsc_push(g_man.buf, in), "from push");
    CHECK(spsc_pop(g_man.buf, f) && f == 1.5f, "from pop");
    CHECK(spsc_empty(g_man.buf), "from empty");
}

static void test_struct_elem(void)
{
    Pair *q = (Pair *)spsc_make(Pair, 4);
    Pair in = {1, 2.5}, out = {0, 0};
    CHECK(spsc_push(q, in), "struct push");
    CHECK(spsc_pop(q, out), "struct pop");
    CHECK(out.a == 1 && out.b == 2.5, "struct data");
    spsc_unmake(q);
}

static void test_next_pow2(void)
{
    CHECK(spsc_next_pow2(0) == 1, "np2 0");
    CHECK(spsc_next_pow2(1) == 1, "np2 1");
    CHECK(spsc_next_pow2(2) == 2, "np2 2");
    CHECK(spsc_next_pow2(3) == 4, "np2 3");
    CHECK(spsc_next_pow2(5) == 8, "np2 5");
    CHECK(spsc_next_pow2(1023) == 1024, "np2 1023");
    CHECK(spsc_next_pow2((size_t)1 << 31) == (size_t)1 << 31, "np2 2^31");
    CHECK(spsc_next_pow2(((size_t)1 << 31) + 1) == (size_t)1 << 32, "np2 2^31+1");
}

/* ---- 并发 1：拷贝逐条，seq 严格递增校验 ---- */
#define CONC_CAP 256
#define CONC_N 200000
static int *g_q;

static void *producer(void *arg)
{
    (void)arg;
    for (int i = 0; i < CONC_N; i++)
        while (!spsc_push(g_q, i))
            ; /* 满则自旋 */
    return NULL;
}

static void *consumer(void *arg)
{
    (void)arg;
    int v;
    for (int i = 0; i < CONC_N; i++)
    {
        while (!spsc_pop(g_q, v))
            ;
        if (v != i)
        {
            g_fail++;
            return NULL;
        }
    }
    return NULL;
}

/* ---- 并发 2：零拷贝块状，两侧独立随机块长（跨界拒绝路径高频触发） ---- */
#define ZC_CAP 512
#define ZC_N 500000
static int *g_zq;

static uint32_t zc_rnd(uint32_t *st)
{
    *st = *st * 1664525u + 1013904223u;
    return *st >> 1;
}

static void *producer_zc(void *arg)
{
    (void)arg;
    uint32_t st = 0xDEADBEEFu;
    uint64_t seq = 0;
    while (seq < ZC_N)
    {
        uint32_t n = 1 + zc_rnd(&st) % 64;
        if ((uint64_t)n > ZC_N - seq)
            n = (uint32_t)(ZC_N - seq);
        int *dst = (int *)spsc_begin_write(g_zq, n);
        if (!dst)
            continue;
        for (uint32_t i = 0; i < n; i++)
            dst[i] = (int)(seq + i);
        spsc_end_write(g_zq, n);
        seq += n;
    }
    return NULL;
}

static void *consumer_zc(void *arg)
{
    (void)arg;
    uint32_t st = 0x13572468u;
    uint64_t exp = 0;
    while (exp < ZC_N)
    {
        uint32_t n = 1 + zc_rnd(&st) % 64;
        if ((uint64_t)n > ZC_N - exp)
            n = (uint32_t)(ZC_N - exp);
        const int *src = (const int *)spsc_begin_read(g_zq, n);
        if (!src)
            continue;
        for (uint32_t i = 0; i < n; i++)
            if (src[i] != (int)(exp + i))
            {
                g_fail++;
                return NULL;
            }
        spsc_end_read(g_zq, n);
        exp += n;
    }
    return NULL;
}

int main(void)
{
    test_basic();
    test_make_invalid();
    test_bulk();
    test_wrap_reject();
    test_zero_copy();
    test_static();
    test_from();
    test_struct_elem();
    test_next_pow2();

    Thread p, c;
    TINT prc = 0, crc = 0;
    g_q = (int *)spsc_make(int, CONC_CAP);
    CHECK(g_q != NULL, "concurrent make");
    if (thread_create(&p, producer, NULL) != 0 || thread_create(&c, consumer, NULL) != 0)
    {
        printf("FAIL: thread_create\n");
        return 1;
    }
    thread_join(p, &prc);
    thread_join(c, &crc);
    CHECK(spsc_len(g_q) == 0, "concurrent drained");
    spsc_unmake(g_q);

    g_zq = (int *)spsc_make(int, ZC_CAP);
    CHECK(g_zq != NULL, "zc make");
    if (thread_create(&p, producer_zc, NULL) != 0 || thread_create(&c, consumer_zc, NULL) != 0)
    {
        printf("FAIL: thread_create zc\n");
        return 1;
    }
    thread_join(p, &prc);
    thread_join(c, &crc);
    CHECK(spsc_len(g_zq) == 0, "zc drained");
    spsc_unmake(g_zq);

    if (g_fail)
        printf("SPSC-FAIL %d\n", g_fail);
    else
        printf("SPSC-OK\n");
    return g_fail != 0;
}
