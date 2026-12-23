/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : log.h
 * @brief : 日志（同步加锁写入、全局 256 KiB 缓冲、raw fd、按大小切割与历史备份）
 *          用法：
 *            LOG_CONFIG("./log/", 1024 * 1024 * 10, 10, "warn");
 *            LOG_INFO("hello world!");
 *            LOG_WARN("%s %d", "hello world!", 123);
 *          FATAL 会直接退出程序；PANIC 会发送中断信号；DPANIC 是 debug 模式下发送中断信号。
 *          ERROR 及以上等级会先把缓冲刷到文件，再写入当前行；WARN 及以下进入全局缓冲。
 *          普通日志在缓冲满、超过 30 秒后的下一次写入、正常退出（atexit）时刷出。
 *          没有显式 flush 接口；_Exit/崩溃会丢未刷出的 WARN/INFO 尾部。
 *          所有日志同时输出到控制台。日志默认存到工作目录下 log.txt，10MB 切割，保留 10 个历史文件。
 * @author : codeofcc
 * @email :
 * @version : 2.0.0
 * @date : 2026/12/23
 * @note 修改记录:
 * - 2.0.0 2026.12.23 改为 zap/glog 式同步写：去掉后台 writeThread；全局 256 KiB 缓冲、
 *   满/30s 懒检查/ERROR+/atexit 刷出；后端改 raw fd（Windows CreateFileA/WriteFile）；
 *   格式化移到锁外并修正 va_list 重用；新增 LOG_SET_LOCK 供 cogo 注入 cogo_mutex。
 *
 * 日志调用线程自己执行格式化、锁内写入与 flush，不创建后台日志线程。
 * 每个进程只使用一份 256 KiB 全局缓冲，不使用每线程 TLS 队列。
 ***********************************************************************************************************************/
#ifndef LOG_H
#define LOG_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 配置日志
 * @param logDir 保存路径，多级目录会自动创建，需要/结尾
 * @param maxSize 单个日志文件大小，单位字节，达到后切割文件按时间命名
 * @param maxBackups 最大保留日志文件数，超过数量会删除最旧的文件
 * @param logLevel 日志等级，写入文件的等级，值为：fatal、panic、dpanic、error、warn、info、debug
 * @return 无
 * @note 未调用时使用默认值：当前工作目录的 log.txt、10MB、保留 10 个、等级 warn。
 *       重复调用会先刷出旧缓冲并关闭旧文件，再应用新配置。
 *       内部使用 raw fd 直接写入，不使用 stdio FILE*。
 */
void LOG_CONFIG(const char* logDir, int maxSize, int maxBackups, const char* logLevel);

/**
 * @brief 锁回调类型
 * @param user LOG_SET_LOCK 传入的用户指针
 * @return 无
 * @note cbase 默认使用内部 OS 互斥锁；cogo 宿主可注入 cogo_mutex 版本。
 */
typedef void (*LogLockFn)(void* user);

/**
 * @brief 设置日志锁回调
 * @param lock 加锁回调，不得为 NULL；必须在返回前获得独占锁
 * @param unlock 解锁回调，不得为 NULL；与 lock 配对调用
 * @param user 传给两个回调的用户指针，可为 NULL
 * @return 无
 * @note 可选接口。必须在首次 LOG_CONFIG 或首次日志调用之前设置，之后不得在并发日志期间更换。
 *       回调必须对 OS 线程和宿主协程都安全（cogo 协程用 cogo_mutex）；日志内部不会嵌套再加锁。
 *       不调用时使用 cbase 自己的 Mutex。
 */
void LOG_SET_LOCK(LogLockFn lock, LogLockFn unlock, void* user);

/**
 * @brief 打印日志（由 LOG_* 宏调用）
 * @param file 调用点文件名
 * @param line 调用点行号
 * @param funcName 调用点函数名
 * @param level 日志等级，0=FATAL，1=PANIC，2=DPANIC，3=ERROR，4=WARN，5=INFO，6=DEBUG
 * @param label 等级标签
 * @param log printf 风格格式字符串，不得为 NULL
 * @param ... 格式化参数
 * @return 无
 * @note 被当前配置等级过滤时在加锁和格式化前返回。
 *       ERROR 及以上在当前调用线程刷出缓冲后执行终止动作；FATAL 退出程序，PANIC（及 debug 下 DPANIC）发送 SIGINT。
 */
void _log(const char* file, int line, const char* funcName, int level, const char* label, const char* log, ...);

#define LOG_FATAL(data, ...) _LOG_HELPER(data, 0, "   FATAL  ", ##__VA_ARGS__)
#define LOG_PANIC(data, ...) _LOG_HELPER(data, 1, "   PANIC  ", ##__VA_ARGS__)
#define LOG_DPANIC(data, ...) _LOG_HELPER(data, 2, "   DPANIC ", ##__VA_ARGS__)
#define LOG_ERROR(data, ...) _LOG_HELPER(data, 3, "   ERROR  ", ##__VA_ARGS__)
#define LOG_WARN(data, ...) _LOG_HELPER(data, 4, "   WARN   ", ##__VA_ARGS__)
#define LOG_INFO(data, ...) _LOG_HELPER(data, 5, "   INFO   ", ##__VA_ARGS__)
#if defined(_DEBUG) || !defined(NDEBUG)
#define LOG_DEBUG(data, ...) _LOG_HELPER(data, 6, "   DEBUG  ", ##__VA_ARGS__)
#else
#define LOG_DEBUG(data, ...)
#endif
#define _LOG_HELPER(data, level, label, ...) _log(__FILE__, __LINE__, __FUNCTION__, level, label, data, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif
