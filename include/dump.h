/***********************************************************************************************************************
 * Copyright (C): 2025-2026, codeofcc. All rights reserved.
 * @file : dump.h
 * @brief : 崩溃转储（原 C++ AC::DumpHelper 的 C 版，区分平台）。
 *          Windows：SetUnhandledExceptionFilter + DbgHelp MiniDumpWriteDump 生成 minidump（.dmp，WinDbg/cdb 可开）。
 *          Linux/macOS：sigaction 信号处理器写**文本崩溃转储**（.dmp.txt：信号/寄存器/回溯地址/内存映射）。
 * @author : codeofcc
 * @email :
 * @version : 1.0.0
 * @date : 2026/12/18
 * @note 修改记录:
 * - 初始化版本 2026.12.18（自 C++ dumpHelper.{h,cpp} 转写，接口一一对应）
 *
 * 文本转储（POSIX，.dmp.txt）格式与分析（完整说明见 README「崩溃转储 dump」章节）：
 *   ==== cbase crash dump (text v1) ====
 *   KIND CRASH|SNAPSHOT / TIME / PID / TID
 *   SIGNAL <num> (<name>) CODE <si_code> ADDR <si_addr>     （仅 CRASH）
 *   REGISTERS
 *   <RIP/PC> <RSP/SP> <RBP/FP> ...（x86_64 / aarch64 全量通用寄存器；崩溃点=PC）
 *   BACKTRACE
 *   FRAME <i> 0x<addr>（处理器内 backtrace() 快照）
 *   MAPS
 *   /proc/self/maps 原文（Linux；每行 start-end perms offset dev inode pathname）
 *   ==== end ====
 * 定位代码行：前提是保存与崩溃版本完全一致的带调试信息二进制（编译加 -g、发布不要 strip；
 *   可执行文件/动态库版本不一致时地址会错位，无法定位到正确行），再用 addr2line 换算地址：
 *   1) 在 MAPS 找地址所在行，取该模块第一行（文件偏移 0）的起始地址作为模块基址 base；
 *   2) PIE / 动态库：模块内地址 = 0x<addr> - base；非 PIE（ET_EXEC）直接用绝对地址；
 *   3) addr2line -e <模块文件> -f -C -i <模块内地址>    （= 函数名 + 文件:行号）
 *   等价：gdb <模块文件> -batch -ex "info line *<模块内地址>"
 *   建议编译选项：-g -fno-omit-frame-pointer -fno-optimize-sibling-calls（减少尾调用/丢帧；内联用 -i 展开）。
 *   系统库/第三方 .so 需用同一版本带符号文件对相应模块单独 addr2line；被 strip 且无调试信息时只能到函数名或地址。
 *
 * 注意：
 * - 默认关闭；dump_set_enabled(1) 会安装/占用 SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGABRT 处理器（覆盖本进程已有同信号
 *   处理器），关闭时恢复 SIG_DFL（同原 C++ 在 Windows 上 SetUnhandledExceptionFilter(NULL) 的行为）。
 * - 依赖：仅 libc / Win32 系统库（Windows 链接 dbghelp）；无第三方依赖，无堆分配。
 */
#ifndef DUMP_H
#define DUMP_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 设置是否启用崩溃转储（原 DumpHelper::SetIsDumpCrash）
 * @param enabled 0=关闭（卸载处理器，恢复系统默认崩溃行为）；非0=启用
 * @note 默认关闭。Windows：SetUnhandledExceptionFilter(NULL / dump_exception_filter)；
 *       Linux/macOS：为 SIGSEGV、SIGBUS、SIGILL、SIGFPE、SIGABRT 安装/卸载 sigaction 处理器。
 *       启用时一次性预热 backtrace 所需运行库（~0.1ms），正常运行路径无开销。
 *       其他平台：空实现。非线程安全（与原实现一致）。
 */
void dump_set_enabled(int enabled);

/**
 * @brief 设置崩溃转储输出目录（原 DumpHelper::SetDumpDirectory）
 * @param directory 目录路径；空串 "" 恢复默认（当前目录 "."）
 * @note 目录不存在时自动递归创建；路径末尾无分隔符时自动补（Windows 用 '\\'，POSIX 用 '/'；
 *       Windows 同时接受 '/'）。目录长度上限 1000 字节（含分隔符），超长打印错误并保持原值。
 *       非空未设防：传 NULL 会崩溃。
 */
void dump_set_directory(const char* directory);

/**
 * @brief 设置转储目录内保留的最大转储文件数（原 DumpHelper::SetDumpMaxFileCount）
 * @param count 最大保留数，默认 500；<=0 表示不限制（不删旧文件）
 * @note 只在崩溃自动转储写文件前轮转：只统计目录内「本模块命名格式」的转储文件
 *       （14 位时间戳 YYYYMMDDHHMMSS + Windows ".dmp" / POSIX ".dmp.txt"），
 *       按文件名时间戳从最老开始删除，直到现有数量 < count 再写新文件（写完后不超过 count 个）。
 *       dump_snapshot 不受目录/轮转/命名规则约束。非线程安全。
 */
void dump_set_max_file_count(int count);

/**
 * @brief 立即把当前进程的转储写到指定文件（原 DumpHelper::Snapshot）
 * @param path 输出文件完整路径（含文件名；相对路径相对当前目录），不参与目录/轮转规则
 * @note Windows：MiniDumpWriteDump(MiniDumpNormal)（不依赖 MSVC 专有 SEH，MSVC/MinGW/zig 通用），
 *       含全部线程栈，输出 minidump 文件（.dmp）；
 *       Linux/macOS：写文本崩溃转储（getcontext 寄存器 + backtrace 回溯地址 + Linux /proc/self/maps；
 *       macOS 无 /proc，MAPS 段给出说明，源文件级支持未实测）。
 *       非空未设防：传 NULL 会崩溃；写失败向 stderr 打印原因。
 */
void dump_snapshot(const char* path);

#ifdef __cplusplus
}
#endif
#endif
