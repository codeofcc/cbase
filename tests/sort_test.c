/* sort_test.c：泛型排序单元测试。输出 SORT-OK / SORT-FAIL n，rc=0 全过。
 * 覆盖面：asc/desc 按值（int/double，负数小数序）、cmp 强类型比较函数
 * （int (*)(const T*, const T*) 签名，int/16B/104B 结构体）、空/单元素边界、已排序/逆序/全等抗退化（三数取中）、10 万随机重复键对拍 stdlib
 * qsort、100 万随机 + 已排序复排（显式栈非递归，无栈溢出）、阈值 8/9 边界、
 * cmp 降序（反向比较函数）。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sort.h"

static int g_fail = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } } while (0)

typedef struct { int key; double v; } Item;           /* 16B */
typedef struct { int key; char pad[100]; } BigItem;   /* 104B 大元素 */

/* sort_cmp 用：元素类型指针签名（调用点强类型检查，无 void* 强转） */
static int int_cmp(const int *x, const int *y)
{
    return (*x > *y) - (*x < *y);
}

static int item_cmp(const Item *p, const Item *q)
{
    return (p->key > q->key) - (p->key < q->key);
}

static int big_cmp(const BigItem *p, const BigItem *q)
{
    return (p->key > q->key) - (p->key < q->key);
}

/* 降序：反向比较函数（qsort 语义返回值取负） */
static int int_rcmp(const int *x, const int *y)
{
    return (*x < *y) - (*x > *y);
}

/* stdlib qsort 对拍用：void* 签名 */
static int int_qcmp(const void *x, const void *y)
{
    return int_cmp((const int *)x, (const int *)y);
}

static int is_sorted_asc_int(const int *a, size_t n)
{
    for (size_t i = 1; i < n; i++)
        if (a[i - 1] > a[i])
            return 0;
    return 1;
}

static int is_sorted_asc_dbl(const double *a, size_t n)
{
    for (size_t i = 1; i < n; i++)
        if (a[i - 1] > a[i])
            return 0;
    return 1;
}

/* 1. sort_asc/sort_desc 基础：空/单/双/已序/逆序/全等 */
static void test_basic(void)
{
    int none[1] = {7};
    sort_asc(none, 0);
    sort_desc(none, 0);
    int one[1] = {7};
    sort_asc(one, 1);
    CHECK(one[0] == 7, "asc n=1 unchanged");
    int two[2] = {2, 1};
    sort_asc(two, 2);
    CHECK(two[0] == 1 && two[1] == 2, "asc n=2");
    int two2[2] = {1, 2};
    sort_desc(two2, 2);
    CHECK(two2[0] == 2 && two2[1] == 1, "desc n=2");

    int sorted[1000], rev[1000], eq[1000];
    for (int i = 0; i < 1000; i++)
    {
        sorted[i] = i;
        rev[i] = 999 - i;
        eq[i] = 42;
    }
    sort_asc(sorted, 1000);
    CHECK(is_sorted_asc_int(sorted, 1000), "asc presorted 1000 (med3)");
    sort_asc(rev, 1000);
    CHECK(is_sorted_asc_int(rev, 1000), "asc reversed 1000 (med3)");
    sort_asc(eq, 1000);
    CHECK(is_sorted_asc_int(eq, 1000), "asc all-equal 1000");
    sort_desc(eq, 1000);
    CHECK(eq[0] == 42 && eq[999] == 42, "desc all-equal 1000");
}

/* 2. double 按值（负数/小数序，memcmp 语义不可替代按值比较） */
static void test_double(void)
{
    double d[6] = {0.5, -1.25, 3.0, -0.25, 2.5, 0.0};
    sort_asc(d, 6);
    CHECK(is_sorted_asc_dbl(d, 6), "sort_asc double");
    CHECK(d[0] == -1.25 && d[5] == 3.0, "sort_asc double ends");
    sort_desc(d, 6);
    CHECK(d[0] == 3.0 && d[5] == -1.25, "sort_desc double");
}

/* 3. sort_cmp：int + Item(16B) + BigItem(104B) + 退化参数安全 */
static void test_cmp(void)
{
    int iv[6] = {5, 3, 6, 1, 4, 2};
    sort_cmp(iv, 6, int_cmp);
    CHECK(iv[0] == 1 && iv[5] == 6, "cmp int order");
    int ev[1] = {3};
    sort_cmp(ev, 0, int_cmp);
    sort_cmp(ev, 1, int_cmp);

    Item its[4] = {{3, 30}, {1, 10}, {4, 40}, {2, 20}};
    sort_cmp(its, 4, item_cmp);
    CHECK(its[0].key == 1 && its[0].v == 10.0, "cmp Item [0] key+v");
    CHECK(its[1].key == 2 && its[1].v == 20.0, "cmp Item [1] key+v");
    CHECK(its[2].key == 3 && its[2].v == 30.0, "cmp Item [2] key+v");
    CHECK(its[3].key == 4 && its[3].v == 40.0, "cmp Item [3] key+v");

    BigItem big[200];
    for (int i = 0; i < 200; i++)
    {
        big[i].key = (i * 7919) % 200;
        memset(big[i].pad, 0, sizeof(big[i].pad));
    }
    sort_cmp(big, 200, big_cmp);
    CHECK(big[0].key == 0 && big[199].key == 199, "cmp BigItem order (104B)");
}

/* 4. cmp 对拍 stdlib qsort（10 万，3 组种子，含大量重复键） */
static void test_qsort_cross(void)
{
    for (int seed = 1; seed <= 3; seed++)
    {
        size_t n = 100000;
        int *x = malloc(n * sizeof(int)), *y = malloc(n * sizeof(int));
        srand((unsigned)seed);
        for (size_t i = 0; i < n; i++)
            x[i] = rand() % 1000;
        memcpy(y, x, n * sizeof(int));
        sort_cmp(x, n, int_cmp);
        qsort(y, n, sizeof(int), int_qcmp);
        CHECK(memcmp(x, y, n * sizeof(int)) == 0, "cmp matches qsort (random+dup)");
        free(x);
        free(y);
    }
}

/* 5. asc/desc 10 万随机（含 asc 后 desc 单调性复查） */
static void test_random_100k(void)
{
    size_t n = 100000;
    int *x = malloc(n * sizeof(int));
    srand(11);
    for (size_t i = 0; i < n; i++)
        x[i] = rand() % 100000;
    sort_asc(x, n);
    CHECK(is_sorted_asc_int(x, n), "sort_asc sorted");
    sort_desc(x, n);
    {
        int mono = 1;
        for (size_t i = 1; i < n; i++)
            if (x[i - 1] < x[i])
            {
                mono = 0;
                break;
            }
        CHECK(mono, "sort_desc monotonic non-increasing");
    }
    free(x);
}

/* 6. 大 n=100 万（显式栈非递归，无栈溢出；已排序复排验 med3 抗退化） */
static void test_1m(void)
{
    size_t n = 1000000;
    int *a = malloc(n * sizeof(int));
    srand(99);
    for (size_t i = 0; i < n; i++)
        a[i] = rand() % 1000000007;
    sort_asc(a, n);
    CHECK(is_sorted_asc_int(a, n), "asc 1M random sorted");
    sort_asc(a, n); /* 已排序输入复排（med3 抗退化） */
    CHECK(is_sorted_asc_int(a, n), "asc 1M presorted re-sort");
    free(a);
}

/* 7. 阈值边界 n=8/9（插排/快排路径切换点）+ cmp 降序反向比较函数 */
static void test_threshold(void)
{
    for (int nn = 8; nn <= 9; nn++)
    {
        int a[9];
        srand(7);
        for (int i = 0; i < nn; i++)
            a[i] = rand() % 100;
        sort_asc(a, (size_t)nn);
        CHECK(is_sorted_asc_int(a, (size_t)nn), "asc threshold boundary");
        sort_desc(a, (size_t)nn);
        CHECK(a[0] >= a[nn - 1], "desc threshold boundary");
    }
    {
        int iv[5] = {1, 5, 2, 4, 3};
        sort_cmp(iv, 5, int_rcmp);
        CHECK(iv[0] == 5 && iv[4] == 1, "cmp desc via reverse comparator");
    }
}

int main(void)
{
    test_basic();
    test_double();
    test_cmp();
    test_qsort_cross();
    test_random_100k();
    test_1m();
    test_threshold();
    printf(g_fail ? "SORT-FAIL %d\n" : "SORT-OK\n", g_fail);
    return g_fail != 0;
}
