/* bigint.c：高精度无符号大整数。见 include/bigint.h 契约说明。 */
#include "bigint.h"

#include <stdio.h>
#include <string.h>

#define BASE64 ((uint64_t)1 << 32)

bigint bigint_make(uint32_t *buf, int cap)
{
    bigint a;
    a.limbs = buf;
    a.len = 0;
    a.cap = cap;
    return a;
}

/* ---------------- 装载 / 输出 ---------------- */

int bigint_load_uint(bigint *a, uint64_t v)
{
    if (a->cap < 2)
        return BIGINT_ERANGE;
    a->limbs[0] = (uint32_t)v;
    a->limbs[1] = (uint32_t)(v >> 32);
    a->len = a->limbs[1] ? 2 : (v ? 1 : 0);
    return BIGINT_OK;
}

/* a *= m（m < 2^32），调用方保证 a->len+1 <= a->cap */
static void mul_small(bigint *a, uint32_t m)
{
    uint32_t carry = 0;
    for (int i = 0; i < a->len; i++) {
        uint64_t t = (uint64_t)a->limbs[i] * m + carry;
        a->limbs[i] = (uint32_t)t;
        carry = (uint32_t)(t >> 32);
    }
    if (carry)
        a->limbs[a->len++] = carry;
}

/* a += v（v < 2^32），调用方保证 a->len+1 <= a->cap */
static void add_small(bigint *a, uint32_t v)
{
    if (a->len == 0) {
        if (v) {
            a->limbs[0] = v;
            a->len = 1;
        }
        return;
    }
    uint64_t t = (uint64_t)a->limbs[0] + v;
    a->limbs[0] = (uint32_t)t;
    uint32_t carry = (uint32_t)(t >> 32);
    for (int i = 1; carry && i < a->len; i++) {
        t = (uint64_t)a->limbs[i] + carry;
        a->limbs[i] = (uint32_t)t;
        carry = (uint32_t)(t >> 32);
    }
    if (carry)
        a->limbs[a->len++] = carry;
}

/* a /= m（m < 2^32），返回余数；a==0 时返回 0 */
static uint32_t div_small(bigint *a, uint32_t m)
{
    uint32_t rem = 0;
    for (int i = a->len - 1; i >= 0; i--) {
        uint64_t cur = ((uint64_t)rem << 32) | a->limbs[i];
        a->limbs[i] = (uint32_t)(cur / m);
        rem = (uint32_t)(cur % m);
    }
    while (a->len > 0 && a->limbs[a->len - 1] == 0)
        a->len--;
    return rem;
}

int bigint_load_str(bigint *a, const char *s)
{
    int digits = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9')
            return BIGINT_EINVAL;
        digits++;
    }
    if (digits == 0)
        return BIGINT_EINVAL;
    if (a->cap < digits / 9 + 2)
        return BIGINT_ERANGE;

    a->len = 0;
    int left = digits % 9; /* 最高不完整块 */
    int pos = 0;
    if (left) {
        uint32_t d = 0;
        for (; pos < left; pos++)
            d = d * 10 + (uint32_t)(s[pos] - '0');
        if (d)
            add_small(a, d);
    }
    for (; pos < digits; pos += 9) { /* 低位在前处理后续 9 位块：a = a*1e9 + blk */
        uint32_t d = 0;
        for (int k = 0; k < 9; k++)
            d = d * 10 + (uint32_t)(s[pos + k] - '0');
        mul_small(a, 1000000000u);
        add_small(a, d);
    }
    return BIGINT_OK;
}

int bigint_to_str(const bigint *a, char *buf, int cap)
{
    if (a->len == 0) {
        if (cap < 2)
            return BIGINT_ERANGE;
        buf[0] = '0';
        buf[1] = '\0';
        return BIGINT_OK;
    }
    if (cap < a->len * 19 + 16)
        return BIGINT_ERANGE;

    /* buf 尾部布局（低→高）：[副本 len 个 limb][块数组 ~1.1len 个 uint32]，均 4 字节对齐；
       输出串写 buf 头部。三者互不重叠（cap 公式 len*19+16 已覆盖）。 */
    char *h = buf + cap;
    h -= (uintptr_t)h & 3; /* 向下 4 字节对齐 */
    uint32_t *blks = (uint32_t *)h - (a->len * 32 / 29 + 2);
    bigint t;
    t.limbs = blks - a->len;
    t.cap = a->len;
    t.len = a->len;
    memcpy(t.limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));

    int nblk = 0;
    while (t.len > 0)
        blks[nblk++] = div_small(&t, 1000000000u);
    char *p = buf;
    p += sprintf(p, "%u", blks[nblk - 1]); /* 最高块去前导零 */
    for (int i = nblk - 2; i >= 0; i--)
        p += sprintf(p, "%09u", blks[i]);
    return BIGINT_OK;
}

/* ---------------- 比较 / 复制 ---------------- */

int bigint_compare(const bigint *a, const bigint *b)
{
    if (a->len != b->len)
        return a->len > b->len ? 1 : -1;
    for (int i = a->len - 1; i >= 0; i--) {
        if (a->limbs[i] != b->limbs[i])
            return a->limbs[i] > b->limbs[i] ? 1 : -1;
    }
    return 0;
}

int bigint_is_zero(const bigint *a)
{
    return a->len == 0;
}

int bigint_copy(const bigint *a, bigint *b)
{
    if (b->cap < a->len)
        return BIGINT_ERANGE;
    memcpy(b->limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));
    b->len = a->len;
    return BIGINT_OK;
}

/* ---------------- 四则运算 ---------------- */

int bigint_add(const bigint *a, const bigint *b, bigint *c)
{
    const uint32_t *pa = a->limbs, *pb = b->limbs;
    int la = a->len, lb = b->len;
    if (la < lb) { /* a 恒为长者（局部交换，不改用户结构体） */
        const uint32_t *tp = pa; pa = pb; pb = tp;
        int tl = la; la = lb; lb = tl;
    }
    if (c->cap < la + 1)
        return BIGINT_ERANGE;
    /* 逐 limb 直算：同位置先读后写，天然支持 c==a / c==b 别名 */
    uint32_t carry = 0;
    int i = 0;
    for (; i < la; i++) {
        uint64_t t = (uint64_t)pa[i] + (i < lb ? pb[i] : 0) + carry;
        c->limbs[i] = (uint32_t)t;
        carry = (uint32_t)(t >> 32);
    }
    c->limbs[la] = carry;
    c->len = carry ? la + 1 : la;
    return BIGINT_OK;
}

int bigint_add_assign(bigint *a, const bigint *b)
{
    return bigint_add(a, b, a);
}

int bigint_sub(const bigint *a, const bigint *b, bigint *c)
{
    if (c->cap < a->len)
        return BIGINT_ERANGE;
    if (c != a)
        memcpy(c->limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));
    uint32_t borrow = 0;
    int i = 0;
    for (; i < b->len; i++) {
        int64_t t = (int64_t)(uint32_t)c->limbs[i] - (int64_t)b->limbs[i] - borrow;
        if (t < 0) {
            t += (int64_t)BASE64;
            borrow = 1;
        } else {
            borrow = 0;
        }
        c->limbs[i] = (uint32_t)t;
    }
    for (; borrow && i < a->len; i++) {
        if (c->limbs[i] == 0) {
            c->limbs[i] = UINT32_MAX; /* 借位穿过 */
        } else {
            c->limbs[i]--;
            borrow = 0;
        }
    }
    c->len = a->len;
    while (c->len > 0 && c->limbs[c->len - 1] == 0)
        c->len--; /* a==b 时正确归到 0（修复原版扫描穿底） */
    return BIGINT_OK;
}

int bigint_sub_assign(bigint *a, const bigint *b)
{
    return bigint_sub(a, b, a);
}

int bigint_mul(const bigint *a, const bigint *b, bigint *c)
{
    if (a->len == 0 || b->len == 0) {
        c->len = 0;
        return BIGINT_OK;
    }
    int n = a->len + b->len;
    if (c->cap < n)
        return BIGINT_ERANGE;
    /* c 不得与 a/b 同缓冲（契约），memset 清零输出区安全 */
    memset(c->limbs, 0, (size_t)n * sizeof(uint32_t));
    for (int i = 0; i < a->len; i++) {
        uint64_t ai = a->limbs[i];
        uint32_t carry = 0;
        for (int j = 0; j <= b->len; j++) { /* j==b.len 时 bj=0 冲尾进位（原版哨兵语义） */
            uint64_t bj = (j < b->len) ? b->limbs[j] : 0;
            uint64_t t = ai * bj + c->limbs[i + j] + carry;
            c->limbs[i + j] = (uint32_t)t;
            carry = (uint32_t)(t >> 32);
        }
    }
    c->len = n;
    while (c->len > 0 && c->limbs[c->len - 1] == 0)
        c->len--;
    return BIGINT_OK;
}

int bigint_mul_assign(bigint *a, const bigint *b)
{
    if (a->len == 0 || b->len == 0) {
        a->len = 0;
        return BIGINT_OK;
    }
    int need = 2 * a->len + b->len + 1; /* 输出 a.len+b.len + 临时副本 a.len */
    if (a->cap < need)
        return BIGINT_ERANGE;
    /* 借 a 尾部做输入副本 t，与输出区 [0, a.len+b.len) 不重叠 */
    bigint t;
    t.limbs = a->limbs + a->len + b->len + 1;
    t.cap = a->len;
    t.len = a->len;
    memcpy(t.limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));
    return bigint_mul(&t, b, a);
}

int bigint_div(const bigint *a, const bigint *b, bigint *q, bigint *mod)
{
    if (b->len == 0)
        return BIGINT_EDIVZERO;
    if (mod == q || mod == a)
        return BIGINT_EINVAL; /* 复用 EINVAL：同结构体冲突禁用（见头文件契约） */
    if (a->len < b->len) {    /* a<b：商 0 余 a */
        if (mod) {
            if (mod->cap < a->len)
                return BIGINT_ERANGE;
            memcpy(mod->limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));
            mod->len = a->len;
        }
        q->len = 0;
        return BIGINT_OK;
    }
    int lenq = a->len - b->len + 1;
    /* 工作区布局（借 q 尾部，起 q+lenq）：
       [Dzone: lenq-1+b.len 升阶除数窗口] [Ezone: b.len+2 倍数乘积] [Rzone: a.len+1 余数(mod NULL 时)] */
    int needD = lenq - 1 + b->len;
    int needE = lenq + b->len; /* E = D_k*times，n 上限 = (b.len+k)+1 <= b.len+lenq */
    int needR = a->len + 1;
    int need = needD + needE + (mod ? 0 : needR);
    if (q->cap < lenq + need)
        return BIGINT_ERANGE;
    if (mod && mod->cap < a->len)
        return BIGINT_ERANGE;

    uint32_t *Dz = q->limbs + lenq;              /* 每轮窗口 [k, k+b.len)：D_k = b 左移 32k 位 */
    bigint r;
    if (mod) {
        /* r←a 必须先于 memset(Dz)：q==a（div_assign）时 Dz 覆盖 a 高位 */
        memcpy(mod->limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));
        r.limbs = mod->limbs;
        r.cap = mod->cap;
        r.len = a->len;
    }
    memset(Dz, 0, (size_t)needD * sizeof(uint32_t));
    bigint D;
    D.cap = b->len;
    bigint E;
    E.limbs = Dz + needD;
    E.cap = needE;
    if (!mod) {
        r.limbs = E.limbs + needE;
        r.cap = needR;
        memcpy(r.limbs, a->limbs, (size_t)a->len * sizeof(uint32_t));
        r.len = a->len;
    }
    memset(q->limbs, 0, (size_t)lenq * sizeof(uint32_t));

    for (int k = lenq - 1; k >= 0; k--) { /* D_k = b 左移 32k 位，limb 数 b.len+k */
        memcpy(Dz + k, b->limbs, (size_t)b->len * sizeof(uint32_t));
        D.limbs = Dz; /* [0,k) 恒 0（上轮 memcpy 起点 > k，memset 初始），[k,k+b.len)=b */
        D.len = b->len + k;
        /* 二分试商：找最大 times 使 D_k*times <= r（times < 2^32，
           因归纳 r < D_{k+1} = D_k*2^32）。原版估倍数策略在 D 顶 limb 大时
           退化为单步减（不可用），此处为等价正确的二分。 */
        uint32_t lo = 0, hi = UINT32_MAX;
        bigint one;
        one.cap = 2;
        while (lo < hi) {
            uint32_t span = hi - lo;
            uint32_t mid = lo + (span >> 1) + (span & 1); /* 中点向上，保证 mid>lo */
            one.limbs = (uint32_t[2]) { mid, 0 };
            one.len = 1;
            bigint_mul(&D, &one, &E);
            if (bigint_compare(&r, &E) >= 0)
                lo = mid;
            else
                hi = mid - 1;
        }
        if (lo > 0) {
            one.limbs = (uint32_t[2]) { lo, 0 };
            one.len = 1;
            bigint_mul(&D, &one, &E);
            bigint_sub(&r, &E, &r);
            q->limbs[k] = lo;
        }
    }
    q->len = lenq;
    while (q->len > 0 && q->limbs[q->len - 1] == 0)
        q->len--;
    if (mod) {
        mod->len = r.len; /* r 即 mod 缓冲，归一化已做 */
    }
    return BIGINT_OK;
}

int bigint_div_assign(bigint *a, const bigint *b, bigint *mod)
{
    return bigint_div(a, b, a, mod);
}
