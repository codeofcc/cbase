/*
 * datetime.h — UTC 墙钟日期时间（ns 表示精度，跨平台，接口参照 Go time 包）
 *
 * 与 Go 的对应：datetime_now↔time.Now、datetime_unix↔time.Unix、
 * datetime_date↔time.Date（无 loc，本模块天然 UTC）、datetime_add↔t.Add、
 * datetime_sub↔t.Sub、datetime_civil↔t.Date()+t.Clock() 合一拆解、
 * datetime_dur_t↔time.Duration（int64 纳秒）、DATETIME_SECOND↔time.Second、
 * datetime_to_unix 系↔t.Unix/t.UnixMilli/t.UnixNano。
 * 时刻与时长分域：时刻用 (sec64, nsec32) 宽域；时长用 int64 纳秒
 * （±292 年，偏移/差值足够）。
 *
 * 域界定（不做什么）：
 *   - 时区/夏令时/本地时间不做——显示用系统 localtime_r/localtime_s。
 *   - 闰秒不做：Unix 时间体制本就抹平闰秒（Go time 同口径）。
 *   - 单调计时不做：测间隔属 codetime 域。
 *   - 解析不做（strptime MSVC 缺失，需要时后加 datetime_parse）。
 *
 * 精度如实分层：ns 是「表示精度」，非「保证精度」。Linux/macOS
 * clock_gettime(CLOCK_REALTIME) 内核 ns 粒度；Windows
 * GetSystemTimePreciseAsFileTime（Win8+）FILETIME 名义 100ns tick，实际
 * 亚毫秒——任何平台的墙钟 ns 都不保证（NTP 抖动即 µs 级）。
 */
#ifndef DATETIME_H
#define DATETIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 时长常量（Go time.Second 系） */
typedef int64_t datetime_dur_t; /* 纳秒，±292 年内不溢出 */
#define DATETIME_NANOSECOND     ((datetime_dur_t)1)
#define DATETIME_MICROSECOND    (1000 * DATETIME_NANOSECOND)
#define DATETIME_MILLISECOND    (1000 * DATETIME_MICROSECOND)
#define DATETIME_SECOND         (1000 * DATETIME_MILLISECOND)

/* 格式化缓冲参考上限："yyyy-mm-dd HH:MM:SS.fffffffff" + NUL 的余量 */
#define DATETIME_FMT_MAX 64

/**
 * @brief UTC 墙钟时刻（值语义，16 字节，可直接赋值/传参）
 * @note sec = Unix 纪元秒（1970-01-01T00:00:00Z 起，可为负），int64 无
 *       2038 问题；nsec ∈ [0, 999999999]。不裸用 time_t（32 位平台 2038）。
 *       零值 {0,0} 是合法时刻（1970 纪元），不代表「未设置」。
 */
typedef struct datetime_s
{
    int64_t sec;
    int32_t nsec;
} datetime_t;

/**
 * @brief 民用历拆解输出（datetime_civil 用；天文纪年：0 年 = 公元前 1 年）
 * @note month ∈ [1,12]、day ∈ [1,31]、sec ∈ [0,60]（60 仅闰秒占位，
 *       本模块取时不会产生）。
 */
typedef struct datetime_civil_s
{
    int year;
    int month;
    int day;
    int hour;
    int min;
    int sec;
    int32_t nsec;
} datetime_civil_t;

/**
 * @brief 当前 UTC 墙钟时刻
 * @return 时刻；系统时钟失灵（如早于 1970）如实返回负值，不钳制。
 */
datetime_t datetime_now(void);

/**
 * @brief 从 Unix 纪元值构造时刻（Go time.Unix）
 * @param sec 纪元秒（可负）；nsec [0, 999999999]，越界未设防不归一。
 */
datetime_t datetime_unix(int64_t sec, int32_t nsec);

/**
 * @brief 从民用历字段构造时刻（Go time.Date，无 loc）
 * @return 对应 UTC 时刻（字段越界按算术外推，不校验——该错就错，不设防：
 *         month=13 即次年 1 月，day=0 即上月末）。
 */
datetime_t datetime_date(int year, int month, int day, int hour, int min,
                         int sec, int32_t nsec);

/**
 * @brief 时刻加时长（Go t.Add）
 * @param d 纳秒时长（可负）
 * @return 归一化后的时刻（nsec 借位进 sec，恒 ∈ [0, 999999999]）
 * @example datetime_add(t, 90 * DATETIME_SECOND + 500000000) // +90.5s
 */
datetime_t datetime_add(datetime_t t, datetime_dur_t d);

/**
 * @brief 时刻差 a - b（Go t.Sub）
 * @return 纳秒时长（可负）；|a-b| < ±292 年时不溢出。
 */
datetime_dur_t datetime_sub(datetime_t a, datetime_t b);

/**
 * @brief 时刻拆解为民用历（Go t.Date()+t.Clock() 合一；Hinnant 算法，
 *        纯算术，恒成功）
 * @return 民用历字段（值返回，16+ 字节开销可忽略）；nsec 同 t.nsec。
 */
datetime_civil_t datetime_civil(datetime_t t);

/**
 * @brief 按格式模板格式化为 UTC
 * @param fmt 格式模板（非 Go 参考时间布局）：字母 y/m/d/H/M/S/f 的连续
 *        重复次数 = 输出位数（不足补零，超宽自然展开），其余字符原样：
 *        y 年 | m 月 | d 日 | H 时 | M 分 | S 秒 | f 秒小数（1..9 位）
 *        未定义字母原样输出，不报错。
 * @param buf 输出缓冲，非空未设防
 * @param cap 缓冲容量
 * @return snprintf 语义：欲写字符数（不含 NUL）；截断不报错，返回值
 *         >= cap 即被截断。
 * @example "yyyymmdd"          → "20261211"
 *          "yyyy-mm-dd"        → "2026-12-11"
 *          "HH:MM:SS.fff"      → "08:30:00.123"
 *          "yyyy-mm-dd HH:MM:SS.fffffffff" → "2026-12-11 08:30:00.123456789"
 */
int datetime_format(datetime_t t, const char *fmt, char *buf, size_t cap);

/* 时刻早于比较（Go t.Before；相等 = !before(a,b) && !before(b,a)） */
static inline int datetime_before(datetime_t a, datetime_t b)
{
    return a.sec < b.sec || (a.sec == b.sec && a.nsec < b.nsec);
}

/* Unix 纪元值读出（Go t.Unix/t.UnixMilli/t.UnixNano） */
static inline int64_t datetime_to_unix(datetime_t t)
{
    return t.sec;
}

static inline int64_t datetime_to_unix_milli(datetime_t t)
{
    return t.sec * 1000 + t.nsec / 1000000;
}

/* 时刻须在 ±292 年（约 1678..2262）内，越界结果未定义（Go t.UnixNano 同口径） */
static inline int64_t datetime_to_unix_nano(datetime_t t)
{
    return t.sec * 1000000000 + t.nsec;
}

#ifdef __cplusplus
}
#endif
#endif
