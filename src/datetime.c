/*
 * datetime.c — datetime.h 实现
 *
 * 换算核心 = Hinnant chrono 兼容算法（days_from_civil / civil_from_days），
 * 纯算术无表无循环。原版变量为无符号，此处全改 int64 有符号——民用字段
 * 越界（month=13、day=0）按算术线性外推，不校验（不设防契约）。
 * 负时刻（1970 前）civil 拆解用 floor 除归一到「日 + 日内正余数」。
 */
#include "datetime.h"
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

/* 天文儒略日数（1970-01-01 = 0，可负）→ 纪元秒，字段越界线性外推 */
static int64_t days_from_civil(int64_t y, int m, int d)
{
    y -= (m <= 2);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;                     /* [0, 399] */
    int64_t mp = m + (m > 2 ? -3 : 9);               /* 3 月起算的月序 */
    int64_t doy = (153 * mp + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* 反向：纪元日数 → 年月日 */
static void civil_from_days(int64_t z, int *yr, int *mo, int *dy)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;                                /* [0, 146096] */
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; /* [0, 399] */
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);         /* [0, 365] */
    int64_t mp = (5 * doy + 2) / 153;                              /* [0, 11] */
    int64_t d = doy - (153 * mp + 2) / 5 + 1;                      /* [1, 31] */
    int64_t m = mp + (mp < 10 ? 3 : -9);                           /* [1, 12] */
    *yr = (int)(y + (m <= 2));
    *mo = (int)m;
    *dy = (int)d;
}

datetime_t datetime_now(void)
{
    datetime_t t;
#ifdef _WIN32
    /* Win8+；FILETIME = 1601-01-01 起 100ns tick → 1970 起秒/纳秒 */
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    uint64_t ns = (ticks - 116444736000000000ULL) * 100ULL;
    t.sec = (int64_t)(ns / 1000000000ULL);
    t.nsec = (int32_t)(ns % 1000000000ULL);
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    t.sec = (int64_t)ts.tv_sec;
    t.nsec = (int32_t)ts.tv_nsec;
#endif
    return t;
}

datetime_t datetime_unix(int64_t sec, int32_t nsec)
{
    datetime_t t;
    t.sec = sec;
    t.nsec = nsec;
    return t;
}

datetime_t datetime_date(int year, int month, int day, int hour, int min,
                         int sec, int32_t nsec)
{
    datetime_t t;
    t.sec = days_from_civil(year, month, day) * 86400
          + (int64_t)hour * 3600 + (int64_t)min * 60 + sec;
    t.nsec = nsec;
    return t;
}

datetime_t datetime_add(datetime_t t, datetime_dur_t d)
{
    /* C 整除向零：d 拆成整秒 + 有符号纳秒余量，余量并入 nsec 后统一借位 */
    int64_t ns = t.nsec + d % 1000000000;
    int64_t carry = d / 1000000000;
    if (ns >= 1000000000) { ns -= 1000000000; carry += 1; }
    else if (ns < 0)      { ns += 1000000000; carry -= 1; }
    t.sec += carry;
    t.nsec = (int32_t)ns;
    return t;
}

datetime_dur_t datetime_sub(datetime_t a, datetime_t b)
{
    int64_t dsec = a.sec - b.sec;
    int32_t dnsec = a.nsec - b.nsec;
    if (dnsec < 0) { dsec -= 1; dnsec += 1000000000; }
    return dsec * 1000000000 + dnsec;
}

datetime_civil_t datetime_civil(datetime_t t)
{
    /* floor 除：负 sec 向历史取整，日内余数恒 [0, 86400) */
    int64_t days = t.sec / 86400;
    int64_t rem = t.sec % 86400;
    if (rem < 0) { rem += 86400; days -= 1; }
    datetime_civil_t c;
    civil_from_days(days, &c.year, &c.month, &c.day);
    c.hour = (int)(rem / 3600);
    c.min = (int)(rem % 3600 / 60);
    c.sec = (int)(rem % 60);
    c.nsec = t.nsec;
    return c;
}

/* 逐字符输出（snprintf 语义：total 记欲写量，buf 只写 cap 内） */
static void emit_ch(char *buf, size_t cap, size_t *pos, int *total, char ch)
{
    (*total)++;
    if (*pos + 1 < cap)
        buf[(*pos)++] = ch;
}

/* 整数按宽度 count 输出：不足左侧补零（负号在补零之前），超宽自然展开 */
static void emit_num(char *buf, size_t cap, size_t *pos, int *total,
                     long long v, int count)
{
    char tmp[24]; /* int 范围最多 "-2147483648" = 11 + NUL */
    int w = snprintf(tmp, sizeof tmp, "%lld", v);
    int neg = (v < 0);
    int zeros = count - (w - neg) - neg;
    if (zeros < 0)
        zeros = 0;
    if (neg)
        emit_ch(buf, cap, pos, total, '-');
    for (int i = 0; i < zeros; i++)
        emit_ch(buf, cap, pos, total, '0');
    for (int i = neg; i < w; i++)
        emit_ch(buf, cap, pos, total, tmp[i]);
}

int datetime_format(datetime_t t, const char *fmt, char *buf, size_t cap)
{
    datetime_civil_t c = datetime_civil(t);
    size_t pos = 0;
    int total = 0;
    for (const char *p = fmt; *p; ) {
        char ch = *p;
        if (ch == 'y' || ch == 'm' || ch == 'd' ||
            ch == 'H' || ch == 'M' || ch == 'S') {
            int count = 1;
            while (p[count] == ch)
                count++;
            p += count;
            long long v = ch == 'y' ? c.year
                        : ch == 'm' ? c.month
                        : ch == 'd' ? c.day
                        : ch == 'H' ? c.hour
                        : ch == 'M' ? c.min
                                    : c.sec;
            emit_num(buf, cap, &pos, &total, v, count);
        } else if (ch == 'f') {
            int count = 1;
            while (p[count] == ch)
                count++;
            p += count;
            char ns[10]; /* nsec ∈ [0, 1e9) 恒非负，9 位定宽 */
            snprintf(ns, sizeof ns, "%09d", c.nsec);
            int take = count < 9 ? count : 9;
            for (int i = 0; i < take; i++)
                emit_ch(buf, cap, &pos, &total, ns[i]);
            for (int i = 9; i < count; i++)
                emit_ch(buf, cap, &pos, &total, '0');
        } else {
            emit_ch(buf, cap, &pos, &total, ch);
            p++;
        }
    }
    if (cap > 0)
        buf[pos] = '\0';
    return total;
}
