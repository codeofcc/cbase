#ifndef LOG_H
#define LOG_H

#ifdef __cplusplus
extern "C" {
#endif
/************************************************************************
* @Project:  	log
* @Decription:  日志
*               用法：
*               LOG_CONFIG("./log/", 1024 * 1024 * 10, 10, "warn");//配置日志             
*               LOG_INFO("hello world!");LOG_WARN("%s %d","hello world!",123);//打印日志
*               FATAL会直接退出程序
*               PANIC会发送中断信号
*               DPANIC是debug模式下发送中断信号
*               ERROR及其以上等级是立刻写文件，频繁调用影响性能，希望立刻记录错误用ERROR。
*               WARN及其以下等级是缓存输出，性能较高，有很小的延时，适合频繁调用，不需要立刻记录的错误用WARN。
*               INFO用于记录普通日志
*               DEBUG只有debug模式才输出
*               所有日志都会输出到控制台
*               日志默认存储到工作目录的log目录下，10MB切割文件，保留10个历史文件。
* @Verision:  	v1.0.0
* @Author:  	Xin Nie
* @Create:  	2026/02/02 13:52:13
* @LastUpdate:  2026/06/05 16:46:12
************************************************************************
* Copyright @ 2026. All rights reserved.
************************************************************************/
/// <summary>
/// 配置日志
/// </summary>
/// <param name="logDir">保存路径，多级目录会自动创建，需要/结尾</param>
/// <param name="maxSize">单个日志文件大小，单位字节，超过会切割文件按时间命名文件</param>
/// <param name="maxBackups">最大保留日志文件数，超过数量会删除最旧的文件</param>
/// <param name="logLevel">日志等级，写入文件的等级，值为：fatal、panic、dpanic、error、warn、info、debug</param>
void LOG_CONFIG(const char* logDir, int maxSize, int maxBackups, const char* logLevel);
/// <summary>
/// 打印日志
/// </summary>
/// <param name="data">字符串</param>
/// <param name="...">格式化参数，与printf一致</param>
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
void _log(const char* file, int line, const char* funcName, int level, const char* label, const char* log, ...);
#define _LOG_HELPER(data, level, label, ...) _log(__FILE__, __LINE__, __FUNCTION__, level, label, data, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif
