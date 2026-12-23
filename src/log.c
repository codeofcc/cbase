#include "log.h"
#include <string.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <signal.h>
#include <errno.h>
#include "thread.h"
#if defined(_WIN32) || defined(_WIN64)
#include <io.h>
#include <direct.h>
#include <windows.h>
#define ACCESS(fileName, accessMode) _access(fileName, accessMode)
#define MKDIR(path) _mkdir(path)
#else
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <dirent.h>
#define ACCESS(fileName, accessMode) access(fileName, accessMode)
#define MKDIR(path) mkdir(path, S_IWUSR | S_IRUSR | S_IXUSR | S_IWGRP | S_IRGRP | S_IXGRP | S_IROTH | S_IXOTH)
#endif

#define MAX_PATH_LEN 1024
#define LOG_BUFFER_CAPACITY (256 * 1024)
#define LOG_FLUSH_INTERVAL_MS 30000ULL
#define LOG_LINE_STACK 1024

#if defined(_WIN32) || defined(_WIN64)
typedef HANDLE LogFileHandle;
#define LOG_FILE_INVALID INVALID_HANDLE_VALUE
#else
typedef int LogFileHandle;
#define LOG_FILE_INVALID (-1)
#endif

static char _logDir[MAX_PATH_LEN] = { 0 };          // 日志文件目录，多级目录会自动创建
static int _maxSize = 1024 * 1024 * 10;             // 限制每个日志文件的大小为10MB
static int _maxBackups = 10;                        // 保留最近的10个日志文件
static int _logLevel = 4;                           // 默认 warn
static LogFileHandle _file = LOG_FILE_INVALID;
static char _fileName[MAX_PATH_LEN + 16] = { 0 };
static char _buffer[LOG_BUFFER_CAPACITY];
static size_t _bufferSize = 0;
static long long _fileSize = 0;
static int _writeFailCount = 0;                     // 文件连续写失败计数，达 3 次丢弃积压并关闭句柄
static unsigned long long _lastFlushMs = 0;
static Mutex _mutex;
static LogLockFn _lockFn = NULL;
static LogLockFn _unlockFn = NULL;
static void* _lockUser = NULL;
static int _isInit = 0;

static void _log_flush_atexit(void);
static unsigned long long _log_monotonic_ms(void);
static time_t getSystemTimeMs(void);
static void getIso8601Format(char* buf, size_t len, time_t time1, int ms);
static void getTimeFileFormat(char* buf, size_t len, time_t time1, int ms);
static time_t timeFileFormatToTimestampMs(const char* filename);
static int createMultiLevelDir(const char* dir);
static void cleanDirectory(const char* path);
static void _log_lock(void);
static void _log_unlock(void);
static int _log_flush_locked(void);
static void _log_close_file_locked(void);
static void _log_rotate_locked(void);
static void _log_write_console(const char* data, size_t len);

#if defined(_WIN32) || defined(_WIN64)
static INIT_ONCE _initOnce = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK _log_init_once(PINIT_ONCE initOnce, PVOID parameter, PVOID* context)
{
	(void)initOnce;
	(void)parameter;
	(void)context;
	mutex_create(&_mutex);
	_lastFlushMs = _log_monotonic_ms();
	atexit(_log_flush_atexit);
	_isInit = 1;
	return TRUE;
}
static void _log_ensure_init(void)
{
	InitOnceExecuteOnce(&_initOnce, _log_init_once, NULL, NULL);
}
#else
static pthread_once_t _initOnce = PTHREAD_ONCE_INIT;
static void _log_init_once(void)
{
	mutex_create(&_mutex);
	_lastFlushMs = _log_monotonic_ms();
	atexit(_log_flush_atexit);
	_isInit = 1;
}
static void _log_ensure_init(void)
{
	pthread_once(&_initOnce, _log_init_once);
}
#endif

static int _log_level_load(void)
{
#if defined(_WIN32) || defined(_WIN64)
	return (int)InterlockedCompareExchange((volatile LONG*)&_logLevel, 0, 0);
#else
	return __atomic_load_n(&_logLevel, __ATOMIC_RELAXED);
#endif
}

static void _log_level_store(int level)
{
#if defined(_WIN32) || defined(_WIN64)
	InterlockedExchange((volatile LONG*)&_logLevel, (LONG)level);
#else
	__atomic_store_n(&_logLevel, level, __ATOMIC_RELAXED);
#endif
}

static void _log_lock(void)
{
	if (_lockFn)
		_lockFn(_lockUser);
	else
		mutex_lock(&_mutex);
}

static void _log_unlock(void)
{
	if (_unlockFn)
		_unlockFn(_lockUser);
	else
		mutex_unlock(&_mutex);
}

void LOG_SET_LOCK(LogLockFn lock, LogLockFn unlock, void* user)
{
	_log_ensure_init();
	_lockFn = lock;
	_unlockFn = unlock;
	_lockUser = user;
}

void LOG_CONFIG(const char* logDir, int maxSize, int maxBackups, const char* logLevel)
{
	int level = _log_level_load();
	if (strcmp(logLevel, "fatal") == 0)
		level = 0;
	else if (strcmp(logLevel, "panic") == 0)
		level = 1;
	else if (strcmp(logLevel, "dpanic") == 0)
		level = 2;
	else if (strcmp(logLevel, "error") == 0)
		level = 3;
	else if (strcmp(logLevel, "warn") == 0)
		level = 4;
	else if (strcmp(logLevel, "info") == 0)
		level = 5;
	else if (strcmp(logLevel, "debug") == 0)
		level = 6;

	_log_ensure_init();
	_log_lock();
	_log_flush_locked();
	_log_close_file_locked();
	_writeFailCount = 0;
	_fileName[0] = 0;
	snprintf(_logDir, sizeof(_logDir), "%s", logDir);
	_maxSize = maxSize;
	_maxBackups = maxBackups;
	_log_level_store(level);
	_lastFlushMs = _log_monotonic_ms();
	_log_unlock();
}

static void _log_flush_atexit(void)
{
	if (!_isInit || _bufferSize == 0)
		return;
	_log_lock();
	_log_flush_locked();
	_log_unlock();
}

static void _log_write_console(const char* data, size_t len)
{
	if (len == 0)
		return;
#if defined(_WIN32) || defined(_WIN64)
	HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
	if (h == NULL || h == INVALID_HANDLE_VALUE)
		return;
	while (len > 0)
	{
		DWORD chunk = len > 0x7FFFFFFF ? 0x7FFF0000 : (DWORD)len;
		DWORD written = 0;
		if (!WriteFile(h, data, chunk, &written, NULL) || written == 0)
			return;
		data += written;
		len -= written;
	}
#else
	while (len > 0)
	{
		ssize_t n = write(STDOUT_FILENO, data, len);
		if (n < 0)
		{
			if (errno == EINTR)
				continue;
			return;
		}
		if (n == 0)
			return;
		data += n;
		len -= (size_t)n;
	}
#endif
}

#if defined(_WIN32) || defined(_WIN64)
static int _log_file_open(const char* fileName)
{
	HANDLE h = CreateFileA(fileName, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
		NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (h == INVALID_HANDLE_VALUE)
		return -1;
	_file = h;
	LARGE_INTEGER sz;
	if (GetFileSizeEx(h, &sz))
		_fileSize = (long long)sz.QuadPart;
	else
		_fileSize = 0;
	return 0;
}

static void _log_file_close(void)
{
	if (_file != INVALID_HANDLE_VALUE)
	{
		CloseHandle(_file);
		_file = INVALID_HANDLE_VALUE;
	}
}

static int _log_file_write(const char* data, size_t len, size_t* done)
{
	size_t off = 0;
	DWORD written = 0;
	while (off < len)
	{
		DWORD chunk = (len - off) > 0x7FFFFFFF ? 0x7FFF0000 : (DWORD)(len - off);
		if (!WriteFile(_file, data + off, chunk, &written, NULL) || written == 0)
		{
			*done = off;
			return -1;
		}
		off += written;
	}
	*done = off;
	return 0;
}
#else
static int _log_file_open(const char* fileName)
{
	int fd = open(fileName, O_WRONLY | O_CREAT | O_APPEND, 0666);
	if (fd < 0)
		return -1;
	_file = fd;
	off_t sz = lseek(fd, 0, SEEK_END);
	_fileSize = sz >= 0 ? (long long)sz : 0;
	return 0;
}

static void _log_file_close(void)
{
	if (_file != -1)
	{
		close(_file);
		_file = -1;
	}
}

static int _log_file_write(const char* data, size_t len, size_t* done)
{
	size_t off = 0;
	while (off < len)
	{
		ssize_t n = write(_file, data + off, len - off);
		if (n < 0)
		{
			if (errno == EINTR)
				continue;
			*done = off;
			return -1;
		}
		if (n == 0)
		{
			*done = off;
			return -1;
		}
		off += (size_t)n;
	}
	*done = off;
	return 0;
}
#endif

static void _log_close_file_locked(void)
{
	_log_file_close();
	_fileSize = 0;
}

static int _log_ensure_file_locked(void)
{
	if (_file != LOG_FILE_INVALID)
		return 0;
	if (!_fileName[0])
	{
		snprintf(_fileName, sizeof(_fileName), "%slog.txt", _logDir);
		if (createMultiLevelDir(_fileName) != 0)
			return -1;
	}
	return _log_file_open(_fileName);
}

static void _log_rotate_locked(void)
{
	_log_file_close();
	_fileSize = 0;
	char str[128];
	char newFileName[1280];
	time_t stampMs = getSystemTimeMs();
	for (int i = 0; i < 10000; ++i)
	{
		getTimeFileFormat(str, sizeof(str), stampMs / 1000, (int)(stampMs % 1000));
		snprintf(newFileName, sizeof(newFileName), "%s%s.txt", _logDir, str);
		if (ACCESS(newFileName, 0) != 0)
			break;
		++stampMs;
	}
	if (rename(_fileName, newFileName) != 0)
	{
		char msg[1400];
		int n = snprintf(msg, sizeof(msg), "Renamed failed %s.\n", newFileName);
		if (n > 0)
			_log_write_console(msg, (size_t)n);
	}
	_fileName[0] = 0;
	cleanDirectory(_logDir);
}

static int _log_flush_locked(void)
{
	if (_bufferSize == 0)
		return 0;

	_log_write_console(_buffer, _bufferSize);
	if (_log_ensure_file_locked() != 0)
	{
		if (++_writeFailCount >= 3)
		{
			_writeFailCount = 0;
			_bufferSize = 0;
			_log_file_close();
			_fileSize = 0;
			_fileName[0] = 0;
		}
		_lastFlushMs = _log_monotonic_ms();
		return -1;
	}

	size_t done = 0;
	if (_log_file_write(_buffer, _bufferSize, &done) != 0)
	{
		_fileSize += (long long)done;
		if (++_writeFailCount >= 3)
		{
			_writeFailCount = 0;
			_bufferSize = 0;
			_log_file_close();
			_fileSize = 0;
			_fileName[0] = 0;
		}
		else if (done > 0)
		{
			memmove(_buffer, _buffer + done, _bufferSize - done);
			_bufferSize -= done;
		}
		_lastFlushMs = _log_monotonic_ms();
		return -1;
	}

	_fileSize += (long long)done;
	_writeFailCount = 0;
	_bufferSize = 0;
	if (_maxSize > 0 && _fileSize >= (long long)_maxSize)
		_log_rotate_locked();
	_lastFlushMs = _log_monotonic_ms();
	return 0;
}

static void _log_direct_write_locked(const char* data, size_t len)
{
	_log_write_console(data, len);
	if (_log_ensure_file_locked() != 0)
	{
		if (++_writeFailCount >= 3)
		{
			_writeFailCount = 0;
			_log_file_close();
			_fileSize = 0;
			_fileName[0] = 0;
		}
		return;
	}
	size_t done = 0;
	if (_log_file_write(data, len, &done) != 0)
	{
		_fileSize += (long long)done;
		if (++_writeFailCount >= 3)
		{
			_writeFailCount = 0;
			_log_file_close();
			_fileSize = 0;
			_fileName[0] = 0;
		}
		return;
	}
	_fileSize += (long long)done;
	_writeFailCount = 0;
	if (_maxSize > 0 && _fileSize >= (long long)_maxSize)
		_log_rotate_locked();
}

static int _log_timeout_due(void)
{
	return _log_monotonic_ms() - _lastFlushMs >= LOG_FLUSH_INTERVAL_MS;
}

static void _log_write_locked(const char* data, size_t len, int level)
{
	if (len > LOG_BUFFER_CAPACITY)
	{
		_log_flush_locked();
		_log_direct_write_locked(data, len);
		return;
	}
	if (_bufferSize + len > LOG_BUFFER_CAPACITY)
		_log_flush_locked();
	if (_bufferSize + len > LOG_BUFFER_CAPACITY)
		return;
	memcpy(_buffer + _bufferSize, data, len);
	_bufferSize += len;
	if (level <= 3 || _log_timeout_due())
		_log_flush_locked();
}

typedef struct _LogLine
{
	char stack[LOG_LINE_STACK];
	char* data;
	size_t len;
	size_t cap;
} LogLine;

static void _log_line_init(LogLine* line)
{
	line->data = line->stack;
	line->len = 0;
	line->cap = sizeof(line->stack);
}

static void _log_line_release(LogLine* line)
{
	if (line->data != line->stack)
		free(line->data);
	line->data = line->stack;
	line->len = 0;
	line->cap = sizeof(line->stack);
}

static int _log_line_append(LogLine* line, const char* data, size_t len)
{
	if (len == 0)
		return 0;
	if (len > SIZE_MAX - line->len)
		return -1;
	if (line->len + len > line->cap)
	{
		size_t cap = line->cap;
		while (cap < line->len + len)
		{
			if (cap > SIZE_MAX / 2)
			{
				cap = line->len + len;
				break;
			}
			cap *= 2;
		}
		char* buf;
		if (line->data == line->stack)
		{
			buf = (char*)malloc(cap);
			if (!buf)
				return -1;
			memcpy(buf, line->stack, line->len);
		}
		else
		{
			buf = (char*)realloc(line->data, cap);
			if (!buf)
				return -1;
		}
		line->data = buf;
		line->cap = cap;
	}
	memcpy(line->data + line->len, data, len);
	line->len += len;
	return 0;
}

static int _log_line_append_cstr(LogLine* line, const char* str)
{
	return _log_line_append(line, str, strlen(str));
}

static int _log_line_append_message(LogLine* line, const char* log, va_list ap)
{
	va_list copy;
	va_copy(copy, ap);
	char stackBuf[512];
	int ret = vsnprintf(stackBuf, sizeof(stackBuf), log, ap);
	if (ret < 0)
	{
		va_end(copy);
		return -1;
	}
	if ((size_t)ret < sizeof(stackBuf))
	{
		int rc = _log_line_append(line, stackBuf, (size_t)ret);
		va_end(copy);
		return rc;
	}
	char* big = (char*)malloc((size_t)ret + 1);
	if (big)
	{
		vsnprintf(big, (size_t)ret + 1, log, copy);
		int rc = _log_line_append(line, big, (size_t)ret);
		free(big);
		va_end(copy);
		return rc;
	}
	va_end(copy);
	return _log_line_append(line, stackBuf, sizeof(stackBuf) - 1);
}

void _log(const char* file, int line, const char* funcName, int level, const char* label, const char* log, ...)
{
	_log_ensure_init();
	if (level > _log_level_load())
		return;

	char timestamp[128];
	char num[64];
	time_t now = getSystemTimeMs();
	getIso8601Format(timestamp, sizeof(timestamp), now / 1000, (int)(now % 1000));

	LogLine out;
	_log_line_init(&out);
	_log_line_append_cstr(&out, timestamp);
	_log_line_append(&out, " ", 1);
	_log_line_append_cstr(&out, label);
	_log_line_append(&out, " ", 1);
	_log_line_append_cstr(&out, file);
	_log_line_append(&out, ":", 1);
	snprintf(num, sizeof(num), "%d", line);
	_log_line_append_cstr(&out, num);
	_log_line_append(&out, " ", 1);
	_log_line_append(&out, "<", 1);
	snprintf(num, sizeof(num), "%lld", (long long)thread_self_id());
	_log_line_append_cstr(&out, num);
	_log_line_append(&out, "> ", 2);
	_log_line_append_cstr(&out, funcName);
	_log_line_append(&out, " ", 1);

	va_list valist;
	va_start(valist, log);
	int ret = _log_line_append_message(&out, log, valist);
	va_end(valist);
	if (ret != 0)
	{
		_log_line_release(&out);
		return;
	}
	_log_line_append(&out, "\r\n", 2);

	_log_lock();
	_log_write_locked(out.data, out.len, level);
	_log_unlock();
	_log_line_release(&out);

	if (level <= 3)
	{
		switch (level)
		{
		case 0:
			exit(1);
			break;
		case 1:
			raise(SIGINT);
			break;
#if defined(_DEBUG) || !defined(NDEBUG)
		case 2:
			raise(SIGINT);
			break;
#endif
		}
	}
}

static unsigned long long _log_monotonic_ms(void)
{
#if defined(_WIN32) || defined(_WIN64)
	return (unsigned long long)GetTickCount64();
#else
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return (unsigned long long)getSystemTimeMs();
	return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)(ts.tv_nsec / 1000000);
#endif
}

static void getIso8601Format(char* buf, size_t len, time_t time1, int ms)
{
	struct tm tmv;
#if defined(_WIN32) || defined(_WIN64)
	_tzset();
	localtime_s(&tmv, &time1);
	long tzOff = -_timezone; // 秒（_timezone 为 UTC-本地，取负即本地偏移）
#else
	localtime_r(&time1, &tmv);
	long tzOff = tmv.tm_gmtoff;
#endif
	long offSec = tzOff < 0 ? -tzOff : tzOff;
	snprintf(buf, len, "%04d-%02d-%02dT%02d:%02d:%02d.%03d%c%02ld:%02ld",
		tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
		tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms,
		tzOff < 0 ? '-' : '+', offSec / 3600, (offSec % 3600) / 60);
}

static void getTimeFileFormat(char* buf, size_t len, time_t time1, int ms)
{
	struct tm tmv;
#if defined(_WIN32) || defined(_WIN64)
	_tzset();
	localtime_s(&tmv, &time1);
#else
	localtime_r(&time1, &tmv);
#endif
	snprintf(buf, len, "%04d-%02d-%02dT%02d_%02d_%02d.%03d",
		tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
		tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms);
}

static int createMultiLevelDir(const char* dir)
{
	size_t dirPathLen = strlen(dir);
	if (dirPathLen >= MAX_PATH_LEN)
		return -1;
	char tmpDirPath[MAX_PATH_LEN] = { 0 };
	for (size_t i = 0; i < dirPathLen; ++i)
	{
		tmpDirPath[i] = dir[i];
		if (tmpDirPath[i] == '\\' || tmpDirPath[i] == '/')
		{
			if (ACCESS(tmpDirPath, 0) != 0)
			{
				int ret = MKDIR(tmpDirPath);
				if (ret != 0)
					return -1;
			}
		}
	}
	return 0;
}

static time_t getSystemTimeMs(void)
{
#if defined(_WIN32) || defined(_WIN64)
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	time_t t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
	return (time_t)((t - 116444736000000000ULL) / 10000);
#elif defined(__unix__) || defined(__APPLE__)
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (time_t)(tv.tv_sec * 1000 + tv.tv_usec / 1000);
#endif
}

static void cleanDirectory(const char* path)
{
#if defined(_WIN32) || defined(_WIN64)
	int fileCount = 0;
	char earlyfile[260] = { 0 };
	time_t current_time, earliest_time = INT64_MAX;
	char pattern[MAX_PATH_LEN + 8];
	snprintf(pattern, sizeof(pattern), "%s\\*", path);
	WIN32_FIND_DATA data;
	HANDLE h = FindFirstFile(pattern, &data);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do
	{
		if (strcmp(data.cFileName, ".") && strcmp(data.cFileName, ".."))
		{
			current_time = timeFileFormatToTimestampMs(data.cFileName);
			if (current_time != -1)
			{
				if (current_time < earliest_time)
				{
					earliest_time = current_time;
					strcpy(earlyfile, data.cFileName);
				}
				fileCount++;
			}
		}
	} while (FindNextFile(h, &data));
	FindClose(h);
	if (fileCount > _maxBackups)
	{
		char fileName[1600];
		snprintf(fileName, sizeof(fileName), "%s%s", _logDir, earlyfile);
		DeleteFile(fileName);
	}
#else
	char earlyfile[512] = { 0 };
	time_t current_time, earliest_time = 0x7FFFFFFFFFFFFFFF;
	int fileCount = 0;
	DIR* dir = opendir(path);
	if (!dir)
		return;
	struct dirent* entry;
	while ((entry = readdir(dir)))
	{
		if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
		{
			current_time = timeFileFormatToTimestampMs(entry->d_name);
			if (current_time != -1)
			{
				if (current_time < earliest_time)
				{
					earliest_time = current_time;
					strcpy(earlyfile, entry->d_name);
				}
				fileCount++;
			}
		}
	}
	closedir(dir);
	if (fileCount > _maxBackups)
	{
		char fileName[1600];
		snprintf(fileName, sizeof(fileName), "%s%s", _logDir, earlyfile);
		unlink(fileName);
	}
#endif
}

static time_t timeFileFormatToTimestampMs(const char* filename)
{
	int year, month, day, hour, minute, second, milli;
	if (sscanf(filename, "%d-%d-%dT%d_%d_%d.%d.txt",
		&year, &month, &day,
		&hour, &minute, &second, &milli) != 7)
	{
		return -1;
	}
	struct tm tm_time = { 0 };
	tm_time.tm_year = year - 1900;
	tm_time.tm_mon = month - 1;
	tm_time.tm_mday = day;
	tm_time.tm_hour = hour;
	tm_time.tm_min = minute;
	tm_time.tm_sec = second;
	tm_time.tm_isdst = -1;
	time_t seconds = mktime(&tm_time);
	if (seconds == (time_t)-1)
		return -1;
	return (time_t)seconds * 1000LL + milli;
}
