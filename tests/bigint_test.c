/* bigint_test.c：bigint 单元+集成测试。输出 BIGINT-OK / BIGINT-FAIL n，rc=0 表示全过。
 * 对拍手段：uint64 直算、代数恒等式、阶乘硬编码值、字符串往返。 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "bigint.h"

static int g_fail = 0;
#define CHECK(cond, msg) \
    do { if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } } while (0)

static uint32_t lcg_state = 0x12345678u;
static uint32_t rnd32(void)
{
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return lcg_state;
}
static uint64_t rnd64(void)
{
    return ((uint64_t)rnd32() << 32) | rnd32();
}

/* 随机 n-limb 大数（最高 limb 非零） */
static void rnd_big(bigint *a, int n)
{
    for (int i = 0; i < n; i++)
        a->limbs[i] = rnd32();
    while (a->limbs[n - 1] == 0)
        a->limbs[n - 1] = rnd32();
    a->len = n;
}

#define CAP_DEC(s) ((s) / 9 + 2)
#define CAP_TOSTR(len) ((len) * 19 + 16)

int main(void)
{
    static uint32_t bufa[512], bufb[512], bufc[512], bufq[512], bufm[512], bufd[1024];
    bigint a = bigint_make(bufa, 512), b = bigint_make(bufb, 512);
    bigint c = bigint_make(bufc, 512), q = bigint_make(bufq, 512);
    bigint m = bigint_make(bufm, 512), d = bigint_make(bufd, 1024);
    char s[2048], s2[2048];

    /* ---- 1. load_uint / to_str 与 uint64 硬值对拍 ---- */
    struct { uint64_t v; const char *want; } uc[] = {
        {0, "0"}, {1, "1"}, {0xFFFFFFFFull, "4294967295"},
        {0x100000000ull, "4294967296"},
        {0xFFFFFFFFFFFFFFFFull, "18446744073709551615"},
        {1234567890123456789ull, "1234567890123456789"},
    };
    for (size_t i = 0; i < sizeof(uc) / sizeof(uc[0]); i++) {
        CHECK(bigint_load_uint(&a, uc[i].v) == BIGINT_OK, "load_uint rc");
        CHECK(bigint_to_str(&a, s, sizeof(s)) == BIGINT_OK, "to_str rc");
        CHECK(strcmp(s, uc[i].want) == 0, "load_uint/to_str value");
    }
    CHECK(bigint_is_zero(&a) == 0, "is_zero nonzero");
    CHECK(bigint_load_uint(&a, 0) == BIGINT_OK && bigint_is_zero(&a), "is_zero zero");

    /* ---- 2. load_str / to_str 往返 + 边界 ---- */
    CHECK(bigint_load_str(&a, "12a34") == BIGINT_EINVAL, "load_str invalid char");
    CHECK(bigint_load_str(&a, "") == BIGINT_EINVAL, "load_str empty");
    CHECK(bigint_load_str(&a, "0000") == BIGINT_OK, "load_str leading zeros");
    CHECK(bigint_to_str(&a, s, sizeof(s)) == BIGINT_OK && strcmp(s, "0") == 0,
          "load_str all zeros -> 0");
    CHECK(bigint_load_str(&a,
          "93326215443944152681699238856266700490715968264381621468592963895217"
          "59999322991560894146397615651828625369792082722375825118521091686400"
          "0000000000000000000000") == BIGINT_OK, "load_str 100!");
    CHECK(bigint_to_str(&a, s, sizeof(s)) == BIGINT_OK &&
          strcmp(s, "9332621544394415268169923885626670049071596826438162146859"
                    "29638952175999932299156089414639761565182862536979208272237"
                    "58251185210916864000000000000000000000000") == 0,
          "100! roundtrip");

    /* ---- 3. add / sub 与 uint64 对拍 + 原位别名 ---- */
    for (int i = 0; i < 200; i++) {
        uint64_t x = rnd64() >> 1, y = rnd64() >> 1; /* < 2^63 和不溢 */
        bigint_load_uint(&a, x);
        bigint_load_uint(&b, y);
        CHECK(bigint_add(&a, &b, &c) == BIGINT_OK, "add rc");
        CHECK(bigint_to_str(&c, s, sizeof(s)) == BIGINT_OK, "to_str rc");
        snprintf(s2, sizeof(s2), "%llu", (unsigned long long)(x + y));
        CHECK(strcmp(s, s2) == 0, "add value");
        if (x >= y) {
            CHECK(bigint_sub(&a, &b, &c) == BIGINT_OK, "sub rc");
            CHECK(bigint_to_str(&c, s, sizeof(s)) == BIGINT_OK, "to_str rc");
            snprintf(s2, sizeof(s2), "%llu", (unsigned long long)(x - y));
            CHECK(strcmp(s, s2) == 0, "sub value");
        }
    }
    /* 边界：2^32-1 + 1 = 2^32；2^32 - 1 = 2^32-1；a==b -> 0（原版扫描穿底回归点） */
    bigint_load_uint(&a, 0xFFFFFFFFull);
    bigint_load_uint(&b, 1);
    bigint_add(&a, &b, &c);
    bigint_to_str(&c, s, sizeof(s));
    CHECK(strcmp(s, "4294967296") == 0, "add carry into new limb");
    bigint_load_uint(&a, 0x100000000ull);
    bigint_sub(&a, &b, &c);
    bigint_to_str(&c, s, sizeof(s));
    CHECK(strcmp(s, "4294967295") == 0, "sub borrow cross limb");
    bigint_sub(&a, &a, &c);
    CHECK(bigint_is_zero(&c), "sub a==b -> 0");
    /* c 与短操作数同缓冲（c==B） */
    bigint_load_uint(&a, 0xFFFFFFFFFFFFFFFFull);
    bigint_load_uint(&b, 1);
    CHECK(bigint_add(&a, &b, &b) == BIGINT_OK, "add alias c==B rc");
    CHECK(bigint_compare(&b, &a) > 0, "add alias c==B value");
    CHECK(bigint_add_assign(&a, &b) == BIGINT_OK, "add_assign rc");

    /* ---- 4. mul：uint64 对拍 + 恒等式 (A+B)(A-B)=A^2-B^2 ---- */
    for (int i = 0; i < 200; i++) {
        uint64_t x = rnd32(), y = rnd32(); /* < 2^32 积不溢 */
        bigint_load_uint(&a, x);
        bigint_load_uint(&b, y);
        CHECK(bigint_mul(&a, &b, &c) == BIGINT_OK, "mul rc");
        CHECK(bigint_to_str(&c, s, sizeof(s)) == BIGINT_OK, "to_str rc");
        snprintf(s2, sizeof(s2), "%llu", (unsigned long long)(x * y));
        CHECK(strcmp(s, s2) == 0, "mul value");
    }
    for (int i = 0; i < 20; i++) {
        rnd_big(&a, 8);
        rnd_big(&b, 8);
        if (bigint_compare(&a, &b) < 0) { bigint t = a; a = b; b = t; } /* a>b */
        bigint_add(&a, &b, &d);          /* d = a+b */
        bigint_sub(&a, &b, &m);          /* m = a-b */
        bigint_mul(&d, &m, &q);          /* q = (a+b)(a-b) */
        bigint_mul(&a, &a, &c);          /* c = a^2 */
        bigint_mul(&b, &b, &d);          /* d = b^2 */
        bigint_sub(&c, &d, &m);          /* m = a^2-b^2 */
        CHECK(bigint_compare(&q, &m) == 0, "mul identity (a+b)(a-b)=a^2-b^2");
    }
    /* (2^32-1)^2 = 18446744065119617025 */
    bigint_load_uint(&a, 0xFFFFFFFFull);
    bigint_mul(&a, &a, &c);
    bigint_to_str(&c, s, sizeof(s));
    CHECK(strcmp(s, "18446744065119617025") == 0, "mul max^2");

    /* ---- 5. div / mod：q*b+r=a、r<b；边界与错误码 ---- */
    CHECK(bigint_load_uint(&b, 0) == BIGINT_OK &&
          bigint_div(&a, &b, &q, &m) == BIGINT_EDIVZERO, "div by zero");
    for (int i = 0; i < 50; i++) {
        rnd_big(&a, 10);
        rnd_big(&b, 3);
        CHECK(bigint_div(&a, &b, &q, &m) == BIGINT_OK, "div rc");
        bigint_mul(&q, &b, &c);      /* c = q*b */
        CHECK(bigint_add(&c, &m, &d) == BIGINT_OK, "add rc");
        CHECK(bigint_compare(&d, &a) == 0, "div q*b+r==a");
        CHECK(bigint_compare(&m, &b) < 0, "div r<b");
    }
    /* b=1：q=a r=0；b=a：q=1 r=0；a<b：q=0 r=a */
    bigint_load_uint(&b, 1);
    bigint_div(&a, &b, &q, &m);
    CHECK(bigint_compare(&q, &a) == 0 && bigint_is_zero(&m), "div b=1");
    bigint_div(&a, &a, &q, &m);
    CHECK(bigint_load_uint(&q, 1) == BIGINT_OK && bigint_is_zero(&m), "div b=a");
    bigint_load_uint(&b, 0xFFFFFFFFFFFFFFFFull); /* b > a(10 limb) 不成立，改小 a */
    bigint_load_uint(&a, 5);
    bigint_div(&a, &b, &q, &m);
    CHECK(bigint_is_zero(&q) && bigint_compare(&m, &a) == 0, "div a<b q=0 r=a");
    /* 除数顶 limb 全 1（原版估倍数策略退化场景） */
    for (int i = 0; i < 3; i++)
        b.limbs[i] = 0xFFFFFFFFu;
    b.len = 3;
    rnd_big(&a, 12);
    CHECK(bigint_div(&a, &b, &q, &m) == BIGINT_OK, "div b=max rc");
    bigint_mul(&q, &b, &c);
    CHECK(bigint_add(&c, &m, &d) == BIGINT_OK, "add rc");
    CHECK(bigint_compare(&d, &a) == 0, "div b=max q*b+r==a");
    CHECK(bigint_compare(&m, &b) < 0, "div b=max r<b");
    /* mod=NULL 档 */
    rnd_big(&a, 10);
    rnd_big(&b, 3);
    bigint_div(&a, &b, &q, &m);
    CHECK(bigint_div(&a, &b, &q, NULL) == BIGINT_OK, "div mod=NULL rc");
    CHECK(bigint_compare(&q, &a) < 0, "div mod=NULL q<a");
    /* div_assign 原位 */
    CHECK(bigint_div_assign(&a, &b, &m) == BIGINT_OK, "div_assign rc");
    CHECK(bigint_compare(&a, &q) == 0, "div_assign value");

    /* ---- 6. 阶乘 100!（原版 mul_assign 链场景） ---- */
    bigint_load_uint(&a, 1);
    for (uint32_t i = 2; i <= 100; i++) {
        CHECK(bigint_load_uint(&b, i) == BIGINT_OK, "load_uint rc");
        CHECK(bigint_mul_assign(&a, &b) == BIGINT_OK, "mul_assign rc");
    }
    CHECK(bigint_to_str(&a, s, sizeof(s)) == BIGINT_OK &&
          strcmp(s, "9332621544394415268169923885626670049071596826438162146859"
                    "29638952175999932299156089414639761565182862536979208272237"
                    "58251185210916864000000000000000000000000") == 0,
          "factorial 100!");

    /* ---- 7. load_str 大数 → to_str 往返（30 limb） ---- */
    rnd_big(&a, 30);
    CHECK(bigint_to_str(&a, s, sizeof(s)) == BIGINT_OK, "to_str big rc");
    CHECK(bigint_load_str(&b, s) == BIGINT_OK, "load_str big rc");
    CHECK(bigint_compare(&a, &b) == 0, "str roundtrip 30 limb");
    CHECK((int)strlen(s) <= 30 * 10, "to_str len bound");

    /* ---- 8. compare / copy ---- */
    bigint_load_uint(&a, 100);
    bigint_load_uint(&b, 99);
    CHECK(bigint_compare(&a, &b) == 1 && bigint_compare(&b, &a) == -1, "compare 1/-1");
    bigint_load_uint(&b, 100);
    CHECK(bigint_compare(&a, &b) == 0, "compare 0");
    CHECK(bigint_copy(&a, &c) == BIGINT_OK && bigint_compare(&a, &c) == 0, "copy");

    /* ---- 9. 错误码 + ERANGE 时缓冲保持原值 ---- */
    static uint32_t small[4], tiny[2];
    bigint sc = bigint_make(small, 4);
    bigint tc = bigint_make(tiny, 2);
    for (int i = 0; i < 4; i++)
        small[i] = 0xAAAAAAAAu;
    for (int i = 0; i < 2; i++)
        tiny[i] = 0xBBBBBBBBu;
    CHECK(bigint_load_str(&a, "18446744073709551616") == BIGINT_OK, "load 2^64"); /* len=3 */
    CHECK(bigint_add(&a, &a, &tc) == BIGINT_ERANGE, "add ERANGE (cap2)");
    CHECK(bigint_mul(&a, &a, &sc) == BIGINT_ERANGE, "mul ERANGE (need 7 > 4)");
    CHECK(bigint_copy(&a, &tc) == BIGINT_ERANGE, "copy ERANGE (3 > 2)");
    CHECK(bigint_load_str(&sc, "115792089237316195423570985008687907853269984665640564039457584007913129639936") == BIGINT_ERANGE,
          "load_str ERANGE (5 > 4)");
    for (int i = 0; i < 4; i++)
        CHECK(small[i] == 0xAAAAAAAAu, "ERANGE keeps buffer");
    /* to_str ERANGE：30 limb 大数需 30*19+16 字节 */
    rnd_big(&a, 30);
    CHECK(bigint_to_str(&a, s, 30 * 19 + 15) == BIGINT_ERANGE, "to_str ERANGE");

    printf(g_fail ? "BIGINT-FAIL %d\n" : "BIGINT-OK\n", g_fail);
    return g_fail ? 1 : 0;
}
