/*
 * datetime_test.c — datetime 模块测试
 *
 * 覆盖：now 合理性、unix/date 固定点（纪元/负时刻/闰日）、civil↔date 随机
 * 往返、date 与系统 timegm/_mkgmtime 对拍、字段越界外推、add/sub 借位互逆、
 * before 序关系、to_unix 系换算、format 模板（示例串/未知字母/截断/cap=0）。
 */
#include "datetime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            g_fail++;                                                     \
            printf("  FAIL %d: %s\n", __LINE__, #cond);                   \
        }                                                                 \
    } while (0)

/* 系统参考实现对拍：UTC 纪元秒（time.h 两分支都需要：struct tm/_mkgmtime/timegm） */
#include <time.h>
#if defined(_WIN32)
static int64_t ref_epoch_sec(int y, int mo, int d, int h, int mi, int s)
{
    struct tm tmv;
    memset(&tmv, 0, sizeof tmv);
    tmv.tm_year = y - 1900;
    tmv.tm_mon = mo - 1;
    tmv.tm_mday = d;
    tmv.tm_hour = h;
    tmv.tm_min = mi;
    tmv.tm_sec = s;
    return (int64_t)_mkgmtime(&tmv);
}
#else
static int64_t ref_epoch_sec(int y, int mo, int d, int h, int mi, int s)
{
    struct tm tmv;
    memset(&tmv, 0, sizeof tmv);
    tmv.tm_year = y - 1900;
    tmv.tm_mon = mo - 1;
    tmv.tm_mday = d;
    tmv.tm_hour = h;
    tmv.tm_min = mi;
    tmv.tm_sec = s;
    return (int64_t)timegm(&tmv);
}
#endif

static void test_now(void)
{
    printf("[1] now 合理性\n");
    datetime_t t = datetime_now();
    CHECK(t.sec > 1700000000); /* 2023-11 之后 */
    CHECK(t.nsec >= 0 && t.nsec < 1000000000);
    /* now → civil → 重构造，差必须 < 1s（拆解无丢失） */
    datetime_civil_t c = datetime_civil(t);
    datetime_t rebuilt = datetime_date(c.year, c.month, c.day, c.hour, c.min,
                                       c.sec, c.nsec);
    datetime_dur_t d = datetime_sub(t, rebuilt);
    CHECK(d > -DATETIME_SECOND && d < DATETIME_SECOND);
}

static void test_fixed_points(void)
{
    printf("[2] 固定点：纪元 / 负时刻 / 闰日\n");
    datetime_t epoch = datetime_unix(0, 0);
    datetime_civil_t c = datetime_civil(epoch);
    CHECK(c.year == 1970 && c.month == 1 && c.day == 1);
    CHECK(c.hour == 0 && c.min == 0 && c.sec == 0 && c.nsec == 0);

    datetime_t t = datetime_date(1970, 1, 1, 0, 0, 0, 0);
    CHECK(t.sec == 0 && t.nsec == 0);

    /* -1s = 1969-12-31 23:59:59 */
    t = datetime_unix(-1, 0);
    c = datetime_civil(t);
    CHECK(c.year == 1969 && c.month == 12 && c.day == 31);
    CHECK(c.hour == 23 && c.min == 59 && c.sec == 59);

    /* -1ns 借位到前一日末：1969-12-31 23:59:59.999999999 */
    t = datetime_unix(-1, 999999999);
    c = datetime_civil(t);
    CHECK(c.year == 1969 && c.month == 12 && c.day == 31);
    CHECK(c.hour == 23 && c.min == 59 && c.sec == 59 && c.nsec == 999999999);

    /* 整日负偏：1969-12-31 00:00:00 */
    t = datetime_unix(-86400, 0);
    c = datetime_civil(t);
    CHECK(c.year == 1969 && c.month == 12 && c.day == 31 && c.hour == 0);

    /* 闰日 */
    t = datetime_date(2000, 2, 29, 12, 0, 0, 0);
    CHECK(t.sec == ref_epoch_sec(2000, 2, 29, 12, 0, 0));
    t = datetime_date(2024, 2, 29, 0, 0, 0, 0);
    CHECK(t.sec == ref_epoch_sec(2024, 2, 29, 0, 0, 0));

    /* 平世纪（1900 非闰年）：MSVC _mkgmtime 对 1970 前日期返回 -1
     *（2299 实测，1969-12-31 亦 -1），系统对拍只用于 1970+（见下），
     * 1900 用 civil 往返 + 与 1970 对拍点的日差断言覆盖 */
    datetime_t feb28 = datetime_date(1900, 2, 28, 0, 0, 0, 0);
    c = datetime_civil(feb28);
    CHECK(c.year == 1900 && c.month == 2 && c.day == 28);
    datetime_t mar1 = datetime_date(1900, 3, 1, 0, 0, 0, 0);
    c = datetime_civil(mar1);
    CHECK(c.year == 1900 && c.month == 3 && c.day == 1);
    CHECK(mar1.sec - feb28.sec == 86400); /* 平年 2 月 28 天 */
    /* 1900 与 1970 的日差对拍（两日期均在 _mkgmtime 域外/内的组合比较） */
    CHECK(datetime_date(1970, 2, 28, 0, 0, 0, 0).sec ==
          ref_epoch_sec(1970, 2, 28, 0, 0, 0));
    CHECK(datetime_date(1970, 3, 1, 0, 0, 0, 0).sec ==
          ref_epoch_sec(1970, 3, 1, 0, 0, 0));

    /* 天文纪年负年（公元前） */
    t = datetime_date(-44, 3, 15, 12, 0, 0, 0);
    CHECK(t.sec < 0);
    c = datetime_civil(t);
    CHECK(c.year == -44 && c.month == 3 && c.day == 15 && c.hour == 12);
}

static void test_roundtrip(void)
{
    printf("[3] civil↔date 随机往返（10000 组）\n");
    srand(20261211u);
    for (int i = 0; i < 10000; i++) {
        int y = 1901 + rand() % 199;   /* [1901, 2099] */
        int mo = 1 + rand() % 12;
        int d = 1 + rand() % 28;
        int h = rand() % 24;
        int mi = rand() % 60;
        int s = rand() % 60;
        int32_t ns = (int32_t)((unsigned)rand() % 1000000000u);
        datetime_t t = datetime_date(y, mo, d, h, mi, s, ns);
        datetime_civil_t c = datetime_civil(t);
        if (c.year != y || c.month != mo || c.day != d || c.hour != h ||
            c.min != mi || c.sec != s || c.nsec != ns) {
            g_fail++;
            printf("  FAIL %d: %04d-%02d-%02d %02d:%02d:%02d.%09d -> "
                   "%04d-%02d-%02d %02d:%02d:%02d.%09d\n",
                   __LINE__, y, mo, d, h, mi, s, ns,
                   c.year, c.month, c.day, c.hour, c.min, c.sec, c.nsec);
        }
    }
}

static void test_against_system(void)
{
    printf("[4] date 与系统 timegm/_mkgmtime 对拍（1000 组）\n");
    srand(19700101u);
    for (int i = 0; i < 1000; i++) {
        int y = 1970 + rand() % 130; /* [1970, 2099] */
        int mo = 1 + rand() % 12;
        int d = 1 + rand() % 28;
        int h = rand() % 24;
        int mi = rand() % 60;
        int s = rand() % 60;
        int64_t got = datetime_date(y, mo, d, h, mi, s, 0).sec;
        int64_t want = ref_epoch_sec(y, mo, d, h, mi, s);
        if (got != want) {
            g_fail++;
            printf("  FAIL %d: %04d-%02d-%02d %02d:%02d:%02d got=%lld want=%lld\n",
                   __LINE__, y, mo, d, h, mi, s, (long long)got, (long long)want);
        }
    }
}

static void test_extrapolation(void)
{
    printf("[5] 字段越界算术外推（不校验）\n");
    /* month=13 → 次年 1 月 */
    CHECK(datetime_date(2026, 13, 1, 0, 0, 0, 0).sec ==
          datetime_date(2027, 1, 1, 0, 0, 0, 0).sec);
    /* month=0 → 上年 12 月 */
    CHECK(datetime_date(2026, 0, 15, 0, 0, 0, 0).sec ==
          datetime_date(2025, 12, 15, 0, 0, 0, 0).sec);
    /* day=0 → 上月末日 */
    CHECK(datetime_date(2026, 1, 0, 0, 0, 0, 0).sec ==
          datetime_date(2025, 12, 31, 0, 0, 0, 0).sec);
    /* day=32 → 次月 1 日（跨闰） */
    CHECK(datetime_date(2024, 1, 32, 0, 0, 0, 0).sec ==
          datetime_date(2024, 2, 1, 0, 0, 0, 0).sec);
    /* hour=24 → 次日 0 点 */
    CHECK(datetime_date(2026, 6, 1, 24, 0, 0, 0).sec ==
          datetime_date(2026, 6, 2, 0, 0, 0, 0).sec);
    /* sec=60 → 下一分钟 */
    CHECK(datetime_date(2026, 6, 1, 0, 0, 60, 0).sec ==
          datetime_date(2026, 6, 1, 0, 1, 0, 0).sec);
}

static void test_add_sub(void)
{
    printf("[6] add/sub 借位与互逆\n");
    datetime_t t = datetime_date(2026, 12, 11, 8, 30, 0, 0);

    /* +90.5s */
    datetime_t a = datetime_add(t, 90 * DATETIME_SECOND + 500000000);
    CHECK(a.sec == t.sec + 90 && a.nsec == 500000000);

    /* nsec 进位：+0.75s 到 0.5s */
    a = datetime_add(datetime_unix(100, 500000000), 750000000);
    CHECK(a.sec == 101 && a.nsec == 250000000);

    /* 负时长借位：-1ns 从整秒退到前秒末 */
    a = datetime_add(datetime_unix(100, 0), -1);
    CHECK(a.sec == 99 && a.nsec == 999999999);

    /* -1.5s：sec 与 nsec 符号任意组合 */
    a = datetime_add(datetime_unix(100, 500000000), -1500000000);
    CHECK(a.sec == 99 && a.nsec == 0);

    /* 互逆：sub(add(t,d), t) == d，多组随机 */
    srand(1234567u);
    for (int i = 0; i < 1000; i++) {
        datetime_dur_t d = (datetime_dur_t)rand() * 1000000 - 1000000000000LL;
        datetime_t x = datetime_add(t, d);
        if (datetime_sub(x, t) != d) {
            g_fail++;
            printf("  FAIL %d: roundtrip d=%lld\n", __LINE__, (long long)d);
        }
        if (datetime_sub(datetime_add(t, d), datetime_add(t, d)) != 0) {
            g_fail++;
            printf("  FAIL %d: self-sub d=%lld\n", __LINE__, (long long)d);
        }
    }

    /* sub 跨秒借位：1.0s - 0.25s = 0.75s */
    CHECK(datetime_sub(datetime_unix(101, 0), datetime_unix(100, 250000000)) ==
          750000000);
    /* 负差：0.25s - 1.0s = -0.75s */
    CHECK(datetime_sub(datetime_unix(100, 250000000), datetime_unix(101, 0)) ==
          -750000000);
}

static void test_before(void)
{
    printf("[7] before 序关系\n");
    datetime_t a = {1, 0}, b = {1, 1}, c2 = {2, 0};
    CHECK(datetime_before(a, b) && datetime_before(b, c2) && datetime_before(a, c2));
    CHECK(!datetime_before(b, a) && !datetime_before(a, a));
    /* 相等 = 双向 !before */
    datetime_t x = {5, 100}, y = {5, 100};
    CHECK(!datetime_before(x, y) && !datetime_before(y, x));
}

static void test_to_unix(void)
{
    printf("[8] to_unix / to_unix_milli / to_unix_nano\n");
    datetime_t t = {1234567890, 123456789};
    CHECK(datetime_to_unix(t) == 1234567890);
    CHECK(datetime_to_unix_milli(t) == 1234567890123);
    CHECK(datetime_to_unix_nano(t) == 1234567890123456789LL);

    /* 负时刻：-0.5s → -500ms */
    datetime_t n = {-1, 500000000};
    CHECK(datetime_to_unix(n) == -1);
    CHECK(datetime_to_unix_milli(n) == -500);
    CHECK(datetime_to_unix_nano(n) == -500000000);

    /* unix() 与 to_unix 互逆 */
    datetime_t r = datetime_unix(-42, 7);
    CHECK(datetime_to_unix(r) == -42 && r.nsec == 7);
}

static void test_format(void)
{
    printf("[9] format 模板\n");
    datetime_t t = datetime_date(2026, 12, 11, 8, 30, 0, 123456789);
    char buf[DATETIME_FMT_MAX];
    int rc;

    rc = datetime_format(t, "yyyymmdd", buf, sizeof buf);
    CHECK(rc == 8 && strcmp(buf, "20261211") == 0);

    rc = datetime_format(t, "yyyy-mm-dd", buf, sizeof buf);
    CHECK(rc == 10 && strcmp(buf, "2026-12-11") == 0);

    rc = datetime_format(t, "HH:MM:SS.fff", buf, sizeof buf);
    CHECK(rc == 12 && strcmp(buf, "08:30:00.123") == 0);

    rc = datetime_format(t, "yyyy-mm-dd HH:MM:SS.fffffffff", buf, sizeof buf);
    CHECK(rc == 29 && strcmp(buf, "2026-12-11 08:30:00.123456789") == 0);

    /* m(月) 与 M(分) 区分 */
    rc = datetime_format(t, "mm dd HH:MM", buf, sizeof buf);
    CHECK(rc == 11 && strcmp(buf, "12 11 08:30") == 0);

    /* 未知字母原样输出 */
    rc = datetime_format(t, "yyyyTmmZ", buf, sizeof buf);
    CHECK(rc == 8 && strcmp(buf, "2026T12Z") == 0);
    rc = datetime_format(t, "x", buf, sizeof buf);
    CHECK(rc == 1 && strcmp(buf, "x") == 0);

    /* 超宽自然展开：yy 数值 4 位宽 > 2 → 原样 4 位；yyyyyy → 补零到 6 位 */
    rc = datetime_format(t, "yy", buf, sizeof buf);
    CHECK(rc == 4 && strcmp(buf, "2026") == 0);
    rc = datetime_format(t, "yyyyyy", buf, sizeof buf);
    CHECK(rc == 6 && strcmp(buf, "002026") == 0);

    /* f 超过 9 位：9 位实际 + 补零 */
    rc = datetime_format(t, "ffffffffffff", buf, sizeof buf);
    CHECK(rc == 12 && strcmp(buf, "123456789000") == 0);

    /* 空模板 */
    rc = datetime_format(t, "", buf, sizeof buf);
    CHECK(rc == 0 && buf[0] == '\0');

    /* 截断：snprintf 语义，返回值 >= cap 即截断 */
    rc = datetime_format(t, "yyyy-mm-dd", buf, 5);
    CHECK(rc == 10 && rc >= 5 && strcmp(buf, "2026") == 0);
    rc = datetime_format(t, "yyyy-mm-dd HH:MM:SS", buf, DATETIME_FMT_MAX);
    CHECK(rc == 19 && strcmp(buf, "2026-12-11 08:30:00") == 0);

    /* cap=0：不写缓冲，返回欲写量 */
    char probe[4];
    memset(probe, 'A', sizeof probe);
    rc = datetime_format(t, "yyyy", probe, 0);
    CHECK(rc == 4 && probe[0] == 'A' && probe[3] == 'A');

    /* 负年：负号在补零之前 */
    datetime_t neg = datetime_date(-44, 3, 15, 0, 0, 0, 0);
    rc = datetime_format(neg, "yyyy", buf, sizeof buf);
    CHECK(rc == 4 && strcmp(buf, "-044") == 0);
    rc = datetime_format(neg, "yyyy-mm-dd", buf, sizeof buf);
    CHECK(rc == 10 && strcmp(buf, "-044-03-15") == 0);
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    test_now();
    test_fixed_points();
    test_roundtrip();
    test_against_system();
    test_extrapolation();
    test_add_sub();
    test_before();
    test_to_unix();
    test_format();
    if (g_fail == 0) {
        printf("DATETIME-OK\n");
        return 0;
    }
    printf("DATETIME-FAIL (%d)\n", g_fail);
    return 1;
}
