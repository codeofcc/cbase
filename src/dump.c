#if !defined(_WIN32) && !defined(_WIN64)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include "dump.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <errno.h>

#if defined(_WIN32) || defined(_WIN64)
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <dbghelp.h>
#include <io.h>
#include <direct.h>
#ifdef _MSC_VER
#pragma comment(lib, "Dbghelp.lib")
#endif
#define _DUMP_SEP '\\'
#define _DUMP_MKDIR(path) _mkdir(path)
#define _DUMP_EXISTS(path) (_access((path), 0) == 0)
#define _DUMP_SUFFIX ".dmp"
#elif defined(__linux__) || defined(__APPLE__)
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>
#include <execinfo.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#define _DUMP_SEP '/'
#define _DUMP_MKDIR(path) mkdir((path), 0755)
#define _DUMP_EXISTS(path) (access((path), F_OK) == 0)
#define _DUMP_SUFFIX ".dmp.txt"
#else
#define _DUMP_SEP '/'
#define _DUMP_SUFFIX ".dmp.txt"
#endif

#define _DUMP_PATH_MAX 1024
#define _DUMP_NAME_MAX 32
#define _DUMP_FRAME_MAX 64

static char _dump_directory[_DUMP_PATH_MAX] = { 0 };
static int _dump_max_file_count = 500;

static const char* _dump_default_directory(void)
{
#if defined(_WIN32) || defined(_WIN64)
	return ".\\";
#else
	return "./";
#endif
}

static const char* _dump_current_directory(void)
{
	if (_dump_directory[0] == 0)
	{
		return _dump_default_directory();
	}
	return _dump_directory;
}

static char* _dump_append_char(char* p, char* end, char value)
{
	if (p < end)
	{
		*p++ = value;
	}
	return p;
}

static char* _dump_append_dec(char* p, char* end, int value, int width)
{
	char digits[16];
	int count = 0;
	unsigned int number = value < 0 ? 0u : (unsigned int)value;
	do
	{
		digits[count++] = (char)('0' + (number % 10));
		number /= 10;
	} while (number != 0 && count < (int)sizeof(digits));
	while (count < width && count < (int)sizeof(digits))
	{
		digits[count++] = '0';
	}
	while (count > 0)
	{
		p = _dump_append_char(p, end, digits[--count]);
	}
	return p;
}

/* 生成 14 位时间戳文件名：YYYYMMDDHHMMSS + 平台后缀 */
static void _dump_build_name(char* name, const struct tm* time_value)
{
	char* p = name;
	char* end = name + _DUMP_NAME_MAX - 1;
	p = _dump_append_dec(p, end, time_value->tm_year + 1900, 4);
	p = _dump_append_dec(p, end, time_value->tm_mon + 1, 2);
	p = _dump_append_dec(p, end, time_value->tm_mday, 2);
	p = _dump_append_dec(p, end, time_value->tm_hour, 2);
	p = _dump_append_dec(p, end, time_value->tm_min, 2);
	p = _dump_append_dec(p, end, time_value->tm_sec, 2);
	const char* suffix = _DUMP_SUFFIX;
	while (*suffix != 0 && p < end)
	{
		*p++ = *suffix++;
	}
	*p = 0;
}

static int _dump_local_time(struct tm* time_value)
{
	time_t now = time(NULL);
	if (now == (time_t)-1)
	{
		return -1;
	}
#if defined(_WIN32) || defined(_WIN64)
	struct tm* local = localtime(&now);
	if (!local)
	{
		return -1;
	}
	*time_value = *local;
#else
	if (!localtime_r(&now, time_value))
	{
		return -1;
	}
#endif
	return 0;
}

static int _dump_join_path(char* path, size_t size, const char* directory, const char* name)
{
	size_t directory_length = strlen(directory);
	size_t name_length = strlen(name);
	if (directory_length + name_length + 1 > size)
	{
		return -1;
	}
	memcpy(path, directory, directory_length);
	memcpy(path + directory_length, name, name_length + 1);
	return 0;
}

/* 逐级创建目录（路径末尾必须带分隔符） */
static int _dump_make_directory(const char* directory)
{
	char path[_DUMP_PATH_MAX];
	size_t length = strlen(directory);
	if (length == 0 || length >= sizeof(path))
	{
		return -1;
	}
	memcpy(path, directory, length + 1);
	for (size_t i = 0; i < length; i++)
	{
		char value = path[i];
		if (value != '/' && value != '\\')
		{
			continue;
		}
#if defined(_WIN32) || defined(_WIN64)
		if (i == 2 && path[1] == ':')
		{
			continue; /* 盘符根 C:\ */
		}
#else
		if (value != '/')
		{
			continue; /* POSIX 下反斜杠是普通字符 */
		}
#endif
		if (i == 0)
		{
			continue; /* 根 "/" 已存在 */
		}
		path[i] = 0;
		if (!_DUMP_EXISTS(path))
		{
			if (_DUMP_MKDIR(path) != 0 && errno != EEXIST)
			{
				return -1;
			}
		}
		path[i] = value;
	}
	if (!_DUMP_EXISTS(path))
	{
		if (_DUMP_MKDIR(path) != 0 && errno != EEXIST)
		{
			return -1;
		}
	}
	return 0;
}

/* 判断文件名是否为本模块生成的转储：14 位数字 + 固定后缀 */
static int _dump_is_dump_name(const char* name)
{
	size_t suffix_length = strlen(_DUMP_SUFFIX);
	if (strlen(name) != 14 + suffix_length)
	{
		return 0;
	}
	if (strcmp(name + 14, _DUMP_SUFFIX) != 0)
	{
		return 0;
	}
	for (int i = 0; i < 14; i++)
	{
		if (name[i] < '0' || name[i] > '9')
		{
			return 0;
		}
	}
	return 1;
}

static void _dump_copy_name(char* target, size_t size, const char* source)
{
	size_t length = strlen(source);
	if (length >= size)
	{
		length = size - 1;
	}
	memcpy(target, source, length);
	target[length] = 0;
}

/* 只扫目标目录的直接子文件，按文件名（时间戳）从最老删起，直到旧文件数 < 上限 */
static void _dump_rotate(void)
{
	if (_dump_max_file_count <= 0)
	{
		return;
	}
	const char* directory = _dump_current_directory();
	for (;;)
	{
		int count = 0;
		char oldest[_DUMP_NAME_MAX] = { 0 };
#if defined(_WIN32) || defined(_WIN64)
		char pattern[_DUMP_PATH_MAX];
		if (_dump_join_path(pattern, sizeof(pattern), directory, "*") != 0)
		{
			return;
		}
		size_t pattern_length = strlen(pattern);
		if (pattern_length + strlen(_DUMP_SUFFIX) + 1 > sizeof(pattern))
		{
			return;
		}
		memcpy(pattern + pattern_length, _DUMP_SUFFIX, strlen(_DUMP_SUFFIX) + 1);
		WIN32_FIND_DATAA file_data;
		HANDLE find_handle = FindFirstFileA(pattern, &file_data);
		if (find_handle == INVALID_HANDLE_VALUE)
		{
			return;
		}
		do
		{
			if (file_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			{
				continue;
			}
			if (!_dump_is_dump_name(file_data.cFileName))
			{
				continue;
			}
			count++;
			if (oldest[0] == 0 || strcmp(file_data.cFileName, oldest) < 0)
			{
				_dump_copy_name(oldest, sizeof(oldest), file_data.cFileName);
			}
		} while (FindNextFileA(find_handle, &file_data));
		FindClose(find_handle);
#elif defined(__linux__) || defined(__APPLE__)
		DIR* directory_handle = opendir(directory);
		if (!directory_handle)
		{
			return;
		}
		struct dirent* entry = NULL;
		while ((entry = readdir(directory_handle)) != NULL)
		{
			if (!_dump_is_dump_name(entry->d_name))
			{
				continue;
			}
			count++;
			if (oldest[0] == 0 || strcmp(entry->d_name, oldest) < 0)
			{
				_dump_copy_name(oldest, sizeof(oldest), entry->d_name);
			}
		}
		closedir(directory_handle);
#else
		return;
#endif
		if (count < _dump_max_file_count || oldest[0] == 0)
		{
			return;
		}
		char path[_DUMP_PATH_MAX];
		if (_dump_join_path(path, sizeof(path), directory, oldest) != 0)
		{
			return;
		}
#if defined(_WIN32) || defined(_WIN64)
		if (!DeleteFileA(path))
		{
			return;
		}
#elif defined(__linux__) || defined(__APPLE__)
		if (unlink(path) != 0)
		{
			return;
		}
#else
		return;
#endif
	}
}

void dump_set_directory(const char* directory)
{
	const char* source = directory[0] == 0 ? _dump_default_directory() : directory;
	size_t length = strlen(source);
	if (length + 1 + _DUMP_NAME_MAX > sizeof(_dump_directory))
	{
		fprintf(stderr, "dump: directory too long\n");
		return;
	}
	memcpy(_dump_directory, source, length);
	char last = _dump_directory[length - 1];
#if defined(_WIN32) || defined(_WIN64)
	if (last != '/' && last != '\\')
	{
		_dump_directory[length++] = '\\';
	}
#else
	if (last != '/')
	{
		_dump_directory[length++] = '/';
	}
#endif
	_dump_directory[length] = 0;
}

void dump_set_max_file_count(int count)
{
	_dump_max_file_count = count;
}

#if defined(_WIN32) || defined(_WIN64)

static int _dump_write_minidump(const char* path, EXCEPTION_POINTERS* exception_pointers)
{
	HANDLE file_handle = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file_handle == INVALID_HANDLE_VALUE)
	{
		fprintf(stderr, "dump: failed to create file %s (error %lu)\n", path, (unsigned long)GetLastError());
		return -1;
	}
	MINIDUMP_EXCEPTION_INFORMATION exception_information;
	MINIDUMP_EXCEPTION_INFORMATION* exception_param = NULL;
	if (exception_pointers)
	{
		exception_information.ThreadId = GetCurrentThreadId();
		exception_information.ExceptionPointers = exception_pointers;
		exception_information.ClientPointers = TRUE;
		exception_param = &exception_information;
	}
	BOOL result = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file_handle, MiniDumpNormal, exception_param, NULL, NULL);
	DWORD error = GetLastError();
	CloseHandle(file_handle);
	if (!result)
	{
		fprintf(stderr, "dump: MiniDumpWriteDump failed (error %lu)\n", (unsigned long)error);
		return -1;
	}
	return 0;
}

static LONG WINAPI _dump_exception_filter(LPEXCEPTION_POINTERS exception_pointers)
{
	const char* directory = _dump_current_directory();
	if (_dump_make_directory(directory) != 0)
	{
		fprintf(stderr, "dump: failed to create directory %s\n", directory);
		return EXCEPTION_EXECUTE_HANDLER;
	}
	_dump_rotate();
	struct tm time_value;
	if (_dump_local_time(&time_value) != 0)
	{
		return EXCEPTION_EXECUTE_HANDLER;
	}
	char name[_DUMP_NAME_MAX];
	_dump_build_name(name, &time_value);
	char path[_DUMP_PATH_MAX];
	if (_dump_join_path(path, sizeof(path), directory, name) != 0)
	{
		return EXCEPTION_EXECUTE_HANDLER;
	}
	_dump_write_minidump(path, exception_pointers);
	return EXCEPTION_EXECUTE_HANDLER;
}

void dump_set_enabled(int enabled)
{
	if (enabled)
	{
		SetUnhandledExceptionFilter(_dump_exception_filter);
	}
	else
	{
		SetUnhandledExceptionFilter(NULL);
	}
}

void dump_snapshot(const char* path)
{
	_dump_write_minidump(path, NULL);
}

#elif defined(__linux__) || defined(__APPLE__)

typedef struct
{
	char data[8192];
	size_t used;
} _DumpText;

static void _dump_text_append(_DumpText* text, const char* value)
{
	size_t length = strlen(value);
	size_t room = sizeof(text->data) - text->used;
	if (length > room)
	{
		length = room;
	}
	memcpy(text->data + text->used, value, length);
	text->used += length;
}

static void _dump_text_append_dec(_DumpText* text, long long value)
{
	char digits[24];
	int count = 0;
	unsigned long long number;
	if (value < 0)
	{
		_dump_text_append(text, "-");
		number = (unsigned long long)(-(value + 1)) + 1;
	}
	else
	{
		number = (unsigned long long)value;
	}
	do
	{
		digits[count++] = (char)('0' + (int)(number % 10));
		number /= 10;
	} while (number != 0 && count < (int)sizeof(digits));
	char output[24];
	for (int i = 0; i < count; i++)
	{
		output[i] = digits[count - 1 - i];
	}
	size_t room = sizeof(text->data) - text->used;
	if ((size_t)count > room)
	{
		count = (int)room;
	}
	memcpy(text->data + text->used, output, (size_t)count);
	text->used += (size_t)count;
}

static void _dump_text_append_hex(_DumpText* text, uintptr_t value)
{
	static const char hex_digits[] = "0123456789abcdef";
	char digits[2 * sizeof(uintptr_t)];
	int count = 0;
	_dump_text_append(text, "0x");
	uintptr_t number = value;
	if (number == 0)
	{
		digits[count++] = '0';
	}
	while (number != 0 && count < (int)sizeof(digits))
	{
		digits[count++] = hex_digits[number & 0xf];
		number >>= 4;
	}
	for (int i = count - 1; i >= 0; i--)
	{
		char one[2];
		one[0] = digits[i];
		one[1] = 0;
		_dump_text_append(text, one);
	}
}

static const char* _dump_signal_name(int signal_number)
{
	switch (signal_number)
	{
	case SIGSEGV:
		return "SIGSEGV";
	case SIGBUS:
		return "SIGBUS";
	case SIGILL:
		return "SIGILL";
	case SIGFPE:
		return "SIGFPE";
	case SIGABRT:
		return "SIGABRT";
	default:
		return "SIGNAL";
	}
}

static void _dump_append_registers(_DumpText* text, const ucontext_t* context)
{
#if defined(__linux__) && defined(__x86_64__)
	const greg_t* registers = context->uc_mcontext.gregs;
	static const struct
	{
		const char* name;
		int index;
	} list[] = {
		{ "RIP", REG_RIP }, { "RSP", REG_RSP }, { "RBP", REG_RBP }, { "EFL", REG_EFL },
		{ "RAX", REG_RAX }, { "RBX", REG_RBX }, { "RCX", REG_RCX }, { "RDX", REG_RDX },
		{ "RSI", REG_RSI }, { "RDI", REG_RDI }, { "R8", REG_R8 }, { "R9", REG_R9 },
		{ "R10", REG_R10 }, { "R11", REG_R11 }, { "R12", REG_R12 }, { "R13", REG_R13 },
		{ "R14", REG_R14 }, { "R15", REG_R15 },
	};
	for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++)
	{
		_dump_text_append(text, list[i].name);
		_dump_text_append(text, " ");
		_dump_text_append_hex(text, (uintptr_t)(unsigned long long)registers[list[i].index]);
		_dump_text_append(text, "\n");
	}
#elif defined(__linux__) && defined(__aarch64__)
	for (int i = 0; i < 31; i++)
	{
		_dump_text_append(text, "X");
		_dump_text_append_dec(text, i);
		_dump_text_append(text, " ");
		_dump_text_append_hex(text, (uintptr_t)context->uc_mcontext.regs[i]);
		_dump_text_append(text, "\n");
	}
	_dump_text_append(text, "SP ");
	_dump_text_append_hex(text, (uintptr_t)context->uc_mcontext.sp);
	_dump_text_append(text, "\nPC ");
	_dump_text_append_hex(text, (uintptr_t)context->uc_mcontext.pc);
	_dump_text_append(text, "\nPSTATE ");
	_dump_text_append_hex(text, (uintptr_t)context->uc_mcontext.pstate);
	_dump_text_append(text, "\n");
#elif defined(__APPLE__)
	(void)context;
	_dump_text_append(text, "# registers not decoded on macOS (use lldb: thread info / register read)\n");
#else
	(void)context;
	_dump_text_append(text, "# registers not decoded for this architecture\n");
#endif
}

static int _dump_write_all(int file_descriptor, const char* data, size_t length)
{
	while (length > 0)
	{
		ssize_t written = write(file_descriptor, data, length);
		if (written < 0)
		{
			if (errno == EINTR)
			{
				continue;
			}
			return -1;
		}
		data += written;
		length -= (size_t)written;
	}
	return 0;
}

static void _dump_write_text(int file_descriptor, int is_snapshot, int signal_number, const siginfo_t* signal_info, const ucontext_t* context)
{
	_DumpText text;
	text.used = 0;
	_dump_text_append(&text, "==== cbase crash dump (text v1) ====\n");
	_dump_text_append(&text, "# Symbolize: build with -g, then addr2line -e <module> -f -C -i <module_offset>\n");
	_dump_text_append(&text, "# module_offset = address - module base (MAPS line of that module with offset 0; PIE/.so)\n");
	_dump_text_append(&text, "# non-PIE executable: use the absolute address directly. See README section dump.\n");
	_dump_text_append(&text, "KIND ");
	_dump_text_append(&text, is_snapshot ? "SNAPSHOT" : "CRASH");
	_dump_text_append(&text, "\nTIME ");
	struct tm time_value;
	if (_dump_local_time(&time_value) == 0)
	{
		char time_text[32];
		char* p = time_text;
		char* end = time_text + sizeof(time_text) - 1;
		p = _dump_append_dec(p, end, time_value.tm_year + 1900, 4);
		p = _dump_append_char(p, end, '-');
		p = _dump_append_dec(p, end, time_value.tm_mon + 1, 2);
		p = _dump_append_char(p, end, '-');
		p = _dump_append_dec(p, end, time_value.tm_mday, 2);
		p = _dump_append_char(p, end, ' ');
		p = _dump_append_dec(p, end, time_value.tm_hour, 2);
		p = _dump_append_char(p, end, ':');
		p = _dump_append_dec(p, end, time_value.tm_min, 2);
		p = _dump_append_char(p, end, ':');
		p = _dump_append_dec(p, end, time_value.tm_sec, 2);
		*p = 0;
		_dump_text_append(&text, time_text);
	}
	_dump_text_append(&text, "\nPID ");
	_dump_text_append_dec(&text, (long long)getpid());
#if defined(__linux__)
	_dump_text_append(&text, " TID ");
	_dump_text_append_dec(&text, (long long)syscall(SYS_gettid));
#endif
	_dump_text_append(&text, "\n");
	if (!is_snapshot)
	{
		_dump_text_append(&text, "SIGNAL ");
		_dump_text_append_dec(&text, signal_number);
		_dump_text_append(&text, " (");
		_dump_text_append(&text, _dump_signal_name(signal_number));
		_dump_text_append(&text, ") CODE ");
		_dump_text_append_dec(&text, signal_info ? (long long)signal_info->si_code : 0);
		_dump_text_append(&text, " ADDR ");
		_dump_text_append_hex(&text, (uintptr_t)(signal_info ? signal_info->si_addr : NULL));
		_dump_text_append(&text, "\n");
	}
	_dump_text_append(&text, "REGISTERS\n");
	_dump_append_registers(&text, context);
	_dump_text_append(&text, "BACKTRACE\n");
	void* frames[_DUMP_FRAME_MAX];
	int frame_count = backtrace(frames, _DUMP_FRAME_MAX);
	if (frame_count <= 0)
	{
		_dump_text_append(&text, "# backtrace unavailable\n");
	}
	for (int i = 0; i < frame_count; i++)
	{
		_dump_text_append(&text, "FRAME ");
		_dump_text_append_dec(&text, i);
		_dump_text_append(&text, " ");
		_dump_text_append_hex(&text, (uintptr_t)frames[i]);
		_dump_text_append(&text, "\n");
	}
	_dump_text_append(&text, "MAPS\n");
	_dump_write_all(file_descriptor, text.data, text.used);
#if defined(__linux__)
	int maps_fd = open("/proc/self/maps", O_RDONLY);
	if (maps_fd >= 0)
	{
		char buffer[4096];
		for (;;)
		{
			ssize_t length = read(maps_fd, buffer, sizeof(buffer));
			if (length <= 0)
			{
				break;
			}
			if (_dump_write_all(file_descriptor, buffer, (size_t)length) != 0)
			{
				break;
			}
		}
		close(maps_fd);
	}
	else
	{
		const char* message = "# cannot open /proc/self/maps\n";
		_dump_write_all(file_descriptor, message, strlen(message));
	}
#else
	const char* message = "# /proc/self/maps unavailable on this platform (macOS: use lldb image list / atos)\n";
	_dump_write_all(file_descriptor, message, strlen(message));
#endif
	const char* tail = "==== end ====\n";
	_dump_write_all(file_descriptor, tail, strlen(tail));
}

static void _dump_write_crash_file(int signal_number, const siginfo_t* signal_info, const ucontext_t* context)
{
	const char* directory = _dump_current_directory();
	if (_dump_make_directory(directory) != 0)
	{
		return;
	}
	_dump_rotate();
	struct tm time_value;
	if (_dump_local_time(&time_value) != 0)
	{
		return;
	}
	char name[_DUMP_NAME_MAX];
	_dump_build_name(name, &time_value);
	char path[_DUMP_PATH_MAX];
	if (_dump_join_path(path, sizeof(path), directory, name) != 0)
	{
		return;
	}
	int file_descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (file_descriptor < 0)
	{
		return;
	}
	_dump_write_text(file_descriptor, 0, signal_number, signal_info, context);
	close(file_descriptor);
}

static void _dump_signal_handler(int signal_number, siginfo_t* signal_info, void* context)
{
	_dump_write_crash_file(signal_number, signal_info, (const ucontext_t*)context);
	/* SA_RESETHAND 已把该信号恢复为 SIG_DFL；解除阻塞后重新发出，保持“被信号杀死”的原始语义 */
	sigset_t signal_set;
	sigemptyset(&signal_set);
	sigaddset(&signal_set, signal_number);
	sigprocmask(SIG_UNBLOCK, &signal_set, NULL);
	raise(signal_number);
	_exit(128 + signal_number);
}

void dump_set_enabled(int enabled)
{
	static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	sigemptyset(&action.sa_mask);
	if (enabled)
	{
		action.sa_sigaction = _dump_signal_handler;
		action.sa_flags = SA_SIGINFO | SA_RESETHAND;
		for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
		{
			sigaction(signals[i], &action, NULL);
		}
		/* 预热：提前加载 backtrace 依赖的 unwinder 与本地时区数据（崩溃时不再触发动态加载/分配） */
		void* warm_frame[1];
		backtrace(warm_frame, 1);
		tzset();
	}
	else
	{
		action.sa_handler = SIG_DFL;
		for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++)
		{
			sigaction(signals[i], &action, NULL);
		}
	}
}

void dump_snapshot(const char* path)
{
	ucontext_t context;
	memset(&context, 0, sizeof(context));
	if (getcontext(&context) != 0)
	{
		fprintf(stderr, "dump: getcontext failed\n");
		return;
	}
	int file_descriptor = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (file_descriptor < 0)
	{
		fprintf(stderr, "dump: failed to create file %s (errno=%d)\n", path, errno);
		return;
	}
	_dump_write_text(file_descriptor, 1, 0, NULL, &context);
	close(file_descriptor);
}

#else

void dump_set_enabled(int enabled)
{
	(void)enabled;
}

void dump_snapshot(const char* path)
{
	(void)path;
}

#endif
