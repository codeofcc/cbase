/**
 * @brief 集成测试（tests/log_conc.c）
 * @note  多线程并发写日志的一致性验证：
 *          - ERROR 级契约"立刻写文件"：join 后立即数行数必须 == 期望值
 *            （若有线程行滞留缓冲则证明 ERROR 直写契约被破坏）
 *          - 所有线程的行都落盘、无串行错乱（线程标记行数一致）
 *        运行后打印 LOGCONC-OK 返回 0。
 *        复测：cmake --build build-rel && ctest -R log_conc --output-on-failure
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "thread.h"
#include "log.h"

#define NTHREAD 4
#define NLINE   50
#define TOTAL   (NTHREAD * NLINE)

static TINT log_writer(void *a)
{
    int id = (int)(intptr_t)a;
    char line[64];
    for (int i = 0; i < NLINE; i++)
    {
        snprintf(line, sizeof(line), "T%d-L%03d", id, i);
        LOG_ERROR("%s", line);
    }
    return 0;
}

static const char *g_logfile = "./lc-log/log.txt"; /* 运行期文件名固定 log.txt，轮转时才改名 */

static int count_lines(const char *needle)
{
    FILE *f = fopen(g_logfile, "r");
    if (!f)
        return -1;
    char buf[1024];
    int n = 0;
    while (fgets(buf, sizeof(buf), f))
        if (needle == NULL || strstr(buf, needle))
            n++;
    fclose(f);
    return n;
}

/* 跨平台测试目录清理：Windows cmd 无 rm，用 rmdir /s /q */
static void rm_rf(const char *dir)
{
#ifdef _WIN32
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rmdir /s /q \"%s\" >nul 2>&1", dir);
#else
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\" >/dev/null 2>&1", dir);
#endif
    if (system(cmd) < 0) {}
}

int main(void)
{
    int failures = 0;
    rm_rf("./lc-log");
    LOG_CONFIG("./lc-log/", 64 * 1024, 4, "error");

    Thread t[NTHREAD];
    for (int i = 0; i < NTHREAD; i++)
        thread_create(&t[i], log_writer, (void *)(intptr_t)i);
    for (int i = 0; i < NTHREAD; i++)
        thread_join(t[i], 0);

    /* ERROR 级立即写文件：join 后立即可数，不得依赖 atexit 刷尾 */
    int total = count_lines(NULL);
    printf("log lines after join: %d (expect %d)\n", total, TOTAL);
    if (total != TOTAL)
    {
        printf("logconc error: ERROR 级 join 后行数 %d != %d（直写契约被破坏或时间戳跨天）\n", total, TOTAL);
        failures++;
    }

    for (int i = 0; i < NTHREAD; i++)
    {
        char needle[16];
        snprintf(needle, sizeof(needle), "T%d-L", i);
        int n = count_lines(needle);
        if (n != NLINE)
        {
            printf("logconc error: thread %d lines %d != %d\n", i, n, NLINE);
            failures++;
        }
    }

    rm_rf("./lc-log");
    if (failures == 0)
    {
        printf("LOGCONC-OK\n");
        return 0;
    }
    printf("LOGCONC-FAILED (%d)\n", failures);
    return 1;
}
