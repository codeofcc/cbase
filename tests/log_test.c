/**
 * @brief 日志行为测试（tests/log_test.c）
 * @note  验证同步日志模型：
 *          - 自定义锁回调被调用
 *          - WARN/INFO 进入全局缓冲，ERROR 触发刷盘
 *          - 超长消息不受 512 字节临时缓冲限制
 *          - 文件达到 maxSize 后轮转出按时间命名的历史文件
 *          - 正常退出时 atexit 刷出缓冲尾部
 *        运行成功打印 LOGTEST-OK。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#if defined(_WIN32) || defined(_WIN64)
#include <process.h>
#else
#include <unistd.h>
#endif
#include "log.h"

static int g_lock_count = 0;
static int g_unlock_count = 0;
static int g_exit_check = 0;
static int g_failures = 0;

static void test_lock(void *user)
{
    (void)user;
    g_lock_count++;
}

static void test_unlock(void *user)
{
    (void)user;
    g_unlock_count++;
}

static void rm_rf(const char *dir)
{
#ifdef _WIN32
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rmdir /s /q \"%s\" >nul 2>&1", dir);
#else
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\" >/dev/null 2>&1", dir);
#endif
    if (system(cmd) < 0)
    {
    }
}

static int count_lines(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return -1;
    char buf[4096];
    int lines = 0;
    while (fgets(buf, sizeof(buf), f))
        lines++;
    fclose(f);
    return lines;
}

static int file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

static int file_contains(const char *path, const char *needle)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    char buf[4096];
    int found = 0;
    while (fgets(buf, sizeof(buf), f))
    {
        if (strstr(buf, needle))
        {
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

static void check_exit_log(void)
{
    if (!g_exit_check)
        return;
    int lines = count_lines("./lt-exit/log.txt");
    if (lines != 2 || !file_contains("./lt-exit/log.txt", "exit-warn") ||
        !file_contains("./lt-exit/log.txt", "exit-info"))
    {
        printf("logtest error: atexit flush lines=%d\n", lines);
        _exit(1);
    }
    rm_rf("./lt-exit");
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (atexit(check_exit_log) != 0)
        return 1;

    rm_rf("./lt-log");
    rm_rf("./lt-rot");
    rm_rf("./lt-exit");

    LOG_SET_LOCK(test_lock, test_unlock, NULL);
    LOG_CONFIG("./lt-log/", 64 * 1024, 4, "info");

    LOG_INFO("buffered-info");
    LOG_WARN("buffered-warn");
    if (file_exists("./lt-log/log.txt"))
    {
        printf("logtest error: buffered logs were written before flush trigger\n");
        g_failures++;
    }

    LOG_ERROR("flush-marker");

    if (count_lines("./lt-log/log.txt") != 3 ||
        !file_contains("./lt-log/log.txt", "buffered-info") ||
        !file_contains("./lt-log/log.txt", "buffered-warn") ||
        !file_contains("./lt-log/log.txt", "flush-marker"))
    {
        printf("logtest error: ERROR flush content mismatch (lines=%d)\n", count_lines("./lt-log/log.txt"));
        g_failures++;
    }

    char longmsg[1600];
    memset(longmsg, 'x', sizeof(longmsg) - 1);
    longmsg[sizeof(longmsg) - 1] = 0;
    memcpy(longmsg, "long-start-", 11);
    memcpy(longmsg + sizeof(longmsg) - 14, "-long-end", 10);
    LOG_INFO("%s", longmsg);
    LOG_ERROR("long-flush");
    if (!file_contains("./lt-log/log.txt", "long-start-") ||
        !file_contains("./lt-log/log.txt", "-long-end"))
    {
        printf("logtest error: long message truncated\n");
        g_failures++;
    }

    if (g_lock_count <= 0 || g_lock_count != g_unlock_count)
    {
        printf("logtest error: lock callbacks lock=%d unlock=%d\n", g_lock_count, g_unlock_count);
        g_failures++;
    }

    LOG_CONFIG("./lt-rot/", 512, 2, "error");
    for (int i = 0; i < 9; i++)
    {
        char payload[180];
        int n = snprintf(payload, sizeof(payload), "rotate-%d-", i);
        if (n > 0 && (size_t)n < sizeof(payload))
        {
            memset(payload + n, 'r', sizeof(payload) - 1 - (size_t)n);
            payload[sizeof(payload) - 1] = 0;
        }
        LOG_ERROR("%s", payload);
    }
    if (count_lines("./lt-rot/log.txt") <= 0)
    {
        printf("logtest error: rotation log.txt missing\n");
        g_failures++;
    }
    /* 至少应有一个按时间命名的历史文件（目录里除 log.txt 外） */
    int rotated = 0;
    {
#ifdef _WIN32
        FILE *p = _popen("dir /b lt-rot\\*.txt", "r");
#else
        FILE *p = popen("ls lt-rot/*.txt 2>/dev/null", "r");
#endif
        if (p)
        {
            char line[512];
            while (fgets(line, sizeof(line), p))
            {
                if (!strstr(line, "log.txt"))
                    rotated = 1;
            }
#ifdef _WIN32
            _pclose(p);
#else
            pclose(p);
#endif
        }
    }
    if (!rotated)
    {
        printf("logtest error: no rotated backup file\n");
        g_failures++;
    }

    if (g_lock_count != g_unlock_count)
    {
        printf("logtest error: lock callbacks unbalanced after config lock=%d unlock=%d\n",
            g_lock_count, g_unlock_count);
        g_failures++;
    }

    LOG_CONFIG("./lt-exit/", 1024 * 1024, 1, "info");
    LOG_WARN("exit-warn");
    LOG_INFO("exit-info");
    if (file_exists("./lt-exit/log.txt"))
    {
        printf("logtest error: exit buffer flushed too early\n");
        g_failures++;
    }

    rm_rf("./lt-log");
    rm_rf("./lt-rot");
    if (g_failures != 0)
    {
        rm_rf("./lt-exit");
        printf("LOGTEST-FAILED (%d)\n", g_failures);
        return 1;
    }
    g_exit_check = 1;
    printf("LOGTEST-OK (exit flush checked at exit)\n");
    return 0;
}
