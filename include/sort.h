/*
 * @file    sort.h
 * @brief   cbase 排序模块：泛型快排（sort_asc / sort_desc / sort_cmp）
 * @version 1.0.0
 * @date    2026/12/10
 *
 * 泛型机制与 array.h/mq.h 同源：函数名固定，元素类型信息在调用点由
 * 数组实参推导（a[i] 直接参与比较、sizeof(*a) 起临时缓冲），无实例化
 * 宏、无 .c。三个接口均在调用点展开为语句块（同 array_append 调用点
 * 赋值的思路）。
 *
 * 自 ac_sort_quick（int 专用快排）转写。与原作的差异：
 * ① 原版 pivot 固定取末元素，已排序输入退化 O(n²) 且递归深度 O(n)（大
 *    数组栈溢出）；本版三数取中 + 显式栈，深度 O(log n)，已排序/逆序/
 *    全等输入均 O(n log n)。
 * ② 原版公开函数为降序（a[j]>x），static 升序副本为死代码；本版升降两
 *    入口明确分开。
 * ③ 原版闭区间 [start,end]；本版排整个数组（n 个元素）。
 * ④ 小区间（<= SORT_INSERTION_THRESHOLD，缺省 8）回退插入排序。
 *
 * @note 排整个数组，原地排序，不稳定（相等元素相对次序不保证）。
 * @note sort_asc/sort_desc：元素类型须支持 <（升）/ >（降）且可按值
 *       拷贝；结构体等无内建比较的类型用 sort_cmp。
 * @note sort_cmp 的比较函数签名为 int (*)(const T *, const T *)，
 *       T 即 a 的元素类型（调用点强类型检查，无 void* 强转），返回
 *       qsort 同款语义（<0/0/>0）。
 * @note 比较须严格弱序（违反得到错误排序结果，不检测），比较不得
 *       修改数组。sort_asc/desc/cmp 的 a、n 实参在宏内多次求值，
 *       不得带副作用（与 array.h 同一口径）。
 * @note 内部端点用 ptrdiff_t（扫描需有符号语义），n 不得超过
 *       PTRDIFF_MAX（现实规模不可能触及）。
 *
 * 用法示例：
 * @code
 *   typedef struct { int key; double v; } Item;
 *
 *   static int item_cmp(const Item *p, const Item *q)   // 元素类型指针
 *   {
 *       return (p->key > q->key) - (p->key < q->key);
 *   }
 *
 *   int a[5] = {3, 1, 2, 5, 4};
 *   sort_asc(a, 5);                                 // {1,2,3,4,5} 按值
 *   sort_desc(a, 5);                                // {5,4,3,2,1} 按值
 *
 *   Item its[4] = {{3,0},{1,0},{4,0},{2,0}};
 *   sort_cmp(its, 4, item_cmp);                     // 按 key 升序，v 随行
 * @endcode
 */
#ifndef SORT_H
#define SORT_H

#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SORT_INSERTION_THRESHOLD
#define SORT_INSERTION_THRESHOLD 8
#endif

/* 内部：交换 a[x] 与 a[y]（tmp 为 sizeof(*a) 字节缓冲） */
#define _SORT_SWAP(a, x, y, tmp)                     \
    do                                               \
    {                                                \
        memcpy((tmp), &(a)[x], sizeof(*(a)));        \
        memcpy(&(a)[x], &(a)[y], sizeof(*(a)));      \
        memcpy(&(a)[y], (tmp), sizeof(*(a)));        \
    } while (0)

/* 内部：比较适配（lt 为真 = x 排 y 前；c 为比较函数指针占位）。
 * cmp 版经 sort_cmp 实参文本替换传入，调用点强类型检查。 */
#define _SORT_LT(c, a, x, y) ((a)[x] < (a)[y])
#define _SORT_GT(c, a, x, y) ((a)[x] > (a)[y])
#define _SORT_CMPFN(c, a, x, y) ((c)(&(a)[x], &(a)[y]) < 0)

/* 内部：快排主体（a/n/lt/cmp 四参，调用点展开；lt 取比较适配宏之一） */
#define _SORT_BODY(a, n, lt, cmp)                                                        \
    do                                                                                   \
    {                                                                                    \
        unsigned char _sort_tmp[sizeof(*(a))];                                           \
        ptrdiff_t _sort_stkl[64], _sort_stkh[64];                                        \
        int _sort_sp = 0;                                                                \
        if ((ptrdiff_t)(n) > 1)                                                          \
        {                                                                                \
            ptrdiff_t _sort_lo = 0, _sort_hi = (ptrdiff_t)(n) - 1;                       \
            for (;;)                                                                     \
            {                                                                            \
                while (_sort_hi - _sort_lo + 1 > SORT_INSERTION_THRESHOLD)               \
                {                                                                        \
                    ptrdiff_t _sort_mid = _sort_lo + (_sort_hi - _sort_lo) / 2;          \
                    ptrdiff_t _sort_i = _sort_lo + 1, _sort_j = _sort_hi;                \
                    /* 三数取中：a[lo]<=a[mid]<=a[hi]；中位数换到 lo 持位 */              \
                    if (lt(cmp, a, _sort_mid, _sort_lo))                                 \
                        _SORT_SWAP(a, _sort_mid, _sort_lo, _sort_tmp);                   \
                    if (lt(cmp, a, _sort_hi, _sort_lo))                                  \
                        _SORT_SWAP(a, _sort_hi, _sort_lo, _sort_tmp);                    \
                    if (lt(cmp, a, _sort_hi, _sort_mid))                                 \
                        _SORT_SWAP(a, _sort_hi, _sort_mid, _sort_tmp);                   \
                    _SORT_SWAP(a, _sort_mid, _sort_lo, _sort_tmp);                       \
                    /* Hoare 持位分区：扫描不触碰 a[_sort_lo] */                          \
                    for (;;)                                                             \
                    {                                                                    \
                        while (_sort_i <= _sort_hi &&                                    \
                               lt(cmp, a, _sort_i, _sort_lo))                                 \
                            _sort_i++;                                                   \
                        while (lt(cmp, a, _sort_lo, _sort_j))                                 \
                            _sort_j--;                                                   \
                        if (_sort_i >= _sort_j)                                          \
                            break;                                                       \
                        _SORT_SWAP(a, _sort_i, _sort_j, _sort_tmp);                      \
                        _sort_i++;                                                       \
                        _sort_j--;                                                       \
                    }                                                                    \
                    _SORT_SWAP(a, _sort_lo, _sort_j, _sort_tmp);                         \
                    /* 小半原地迭代，大半压栈（栈深 <= log2(n)） */                       \
                    if (_sort_j - _sort_lo < _sort_hi - _sort_j)                         \
                    {                                                                    \
                        if (_sort_hi > _sort_j)                                          \
                        {                                                                \
                            _sort_stkl[_sort_sp] = _sort_j + 1;                          \
                            _sort_stkh[_sort_sp] = _sort_hi;                             \
                            _sort_sp++;                                                  \
                        }                                                                \
                        _sort_hi = _sort_j - 1;                                          \
                    }                                                                    \
                    else                                                                 \
                    {                                                                    \
                        if (_sort_j > _sort_lo)                                          \
                        {                                                                \
                            _sort_stkl[_sort_sp] = _sort_lo;                             \
                            _sort_stkh[_sort_sp] = _sort_j - 1;                          \
                            _sort_sp++;                                                  \
                        }                                                                \
                        _sort_lo = _sort_j + 1;                                          \
                    }                                                                    \
                }                                                                        \
                /* 小区间插入排序（相邻交换，无 key 副本） */                             \
                {                                                                        \
                    ptrdiff_t _sort_k, _sort_m;                                          \
                    for (_sort_k = _sort_lo + 1; _sort_k <= _sort_hi; _sort_k++)         \
                        for (_sort_m = _sort_k;                                          \
                             _sort_m > _sort_lo &&                                       \
                             lt(cmp, a, _sort_m, _sort_m - 1);                                \
                             _sort_m--)                                                  \
                            _SORT_SWAP(a, _sort_m, _sort_m - 1, _sort_tmp);              \
                }                                                                        \
                if (_sort_sp == 0)                                                       \
                    break;                                                               \
                _sort_sp--;                                                              \
                _sort_lo = _sort_stkl[_sort_sp];                                         \
                _sort_hi = _sort_stkh[_sort_sp];                                         \
            }                                                                            \
        }                                                                                \
    } while (0)

/**
 * @brief 升序排序（按值比较）
 * @param a 数组（可为 NULL，n==0 时安全）
 * @param n 元素数
 * @note 元素类型须支持 < 且可按值拷贝。
 */
#define sort_asc(a, n) _SORT_BODY(a, n, _SORT_LT, 0)

/**
 * @brief 降序排序（按值比较）
 * @param a 数组（可为 NULL，n==0 时安全）
 * @param n 元素数
 * @note 元素类型须支持 > 且可按值拷贝。
 */
#define sort_desc(a, n) _SORT_BODY(a, n, _SORT_GT, 0)

/**
 * @brief 按比较方法排序
 * @param a 数组（可为 NULL，n==0 时安全）
 * @param n 元素数
 * @param cmp 比较函数 int (*)(const T *, const T *)，T 为 a 的元素
 *        类型，返回 qsort 语义（<0/0/>0）
 * @note 任意元素类型（含结构体）；比较函数在调用点强类型检查。
 */
#define sort_cmp(a, n, cmp) _SORT_BODY(a, n, _SORT_CMPFN, (cmp))

#ifdef __cplusplus
}
#endif
#endif
