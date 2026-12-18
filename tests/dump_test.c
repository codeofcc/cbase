#if defined(_WIN32) || defined(_WIN64)
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <io.h>
#include <direct.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <dirent.h>
#include <signal.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dump.h"

#if defined(_WIN32) || defined(_WIN64)
#define TEST_SUFFIX ".dmp"
#else
#define TEST_SUFFIX ".dmp.txt"
#endif

#define TEST_DIR "dump_test_tmp"
#define TEST_NESTED "dump_test_tmp/n1/n2"

static int g_failures = 0;

#define CHECK(condition, message)                         \
	do                                                    \
	{                                                     \
		if (!(condition))                                 \
		{                                                 \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, message); \
			g_failures++;                                 \
		}                                                 \
	} while (0)

typedef struct
{
	int spawn_failed;
	int timed_out;
	int terminated_by_signal;
	int signal_number;
	int exit_code;
} ChildResult;

static int path_exists(const char* path)
{
#if defined(_WIN32) || defined(_WIN64)
	return _access(path, 0) == 0;
#else
	return access(path, F_OK) == 0;
#endif
}

static void ensure_dir(const char* path)
{
#if defined(_WIN32) || defined(_WIN64)
	_mkdir(path);
#else
	mkdir(path, 0755);
#endif
}

static void remove_dir(const char* path)
{
#if defined(_WIN32) || defined(_WIN64)
	RemoveDirectoryA(path);
#else
	rmdir(path);
#endif
}

static int count_files(const char* directory)
{
	int count = 0;
#if defined(_WIN32) || defined(_WIN64)
	char pattern[512];
	snprintf(pattern, sizeof(pattern), "%s\\*", directory);
	WIN32_FIND_DATAA file_data;
	HANDLE find_handle = FindFirstFileA(pattern, &file_data);
	if (find_handle == INVALID_HANDLE_VALUE)
	{
		return 0;
	}
	do
	{
		if (file_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		{
			continue;
		}
		count++;
	} while (FindNextFileA(find_handle, &file_data));
	FindClose(find_handle);
#else
	DIR* directory_handle = opendir(directory);
	if (!directory_handle)
	{
		return 0;
	}
	struct dirent* entry = NULL;
	while ((entry = readdir(directory_handle)) != NULL)
	{
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
		{
			continue;
		}
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		struct stat info;
		if (stat(path, &info) == 0 && S_ISREG(info.st_mode))
		{
			count++;
		}
	}
	closedir(directory_handle);
#endif
	return count;
}

static void clean_files(const char* directory)
{
#if defined(_WIN32) || defined(_WIN64)
	char pattern[512];
	snprintf(pattern, sizeof(pattern), "%s\\*", directory);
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
		char path[1024];
		snprintf(path, sizeof(path), "%s\\%s", directory, file_data.cFileName);
		DeleteFileA(path);
	} while (FindNextFileA(find_handle, &file_data));
	FindClose(find_handle);
#else
	DIR* directory_handle = opendir(directory);
	if (!directory_handle)
	{
		return;
	}
	struct dirent* entry = NULL;
	while ((entry = readdir(directory_handle)) != NULL)
	{
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
		{
			continue;
		}
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		struct stat info;
		if (stat(path, &info) == 0 && S_ISREG(info.st_mode))
		{
			unlink(path);
		}
	}
	closedir(directory_handle);
#endif
}

static void write_small_file(const char* path, const char* content)
{
	FILE* file = fopen(path, "wb");
	if (!file)
	{
		return;
	}
	fwrite(content, 1, strlen(content), file);
	fclose(file);
}

static int find_first_file(const char* directory, char* name, size_t size)
{
#if defined(_WIN32) || defined(_WIN64)
	char pattern[512];
	snprintf(pattern, sizeof(pattern), "%s\\*", directory);
	WIN32_FIND_DATAA file_data;
	HANDLE find_handle = FindFirstFileA(pattern, &file_data);
	if (find_handle == INVALID_HANDLE_VALUE)
	{
		return -1;
	}
	int found = -1;
	do
	{
		if (file_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
		{
			continue;
		}
		snprintf(name, size, "%s", file_data.cFileName);
		found = 0;
		break;
	} while (FindNextFileA(find_handle, &file_data));
	FindClose(find_handle);
	return found;
#else
	DIR* directory_handle = opendir(directory);
	if (!directory_handle)
	{
		return -1;
	}
	int found = -1;
	struct dirent* entry = NULL;
	while ((entry = readdir(directory_handle)) != NULL)
	{
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
		{
			continue;
		}
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		struct stat info;
		if (stat(path, &info) == 0 && S_ISREG(info.st_mode))
		{
			snprintf(name, size, "%s", entry->d_name);
			found = 0;
			break;
		}
	}
	closedir(directory_handle);
	return found;
#endif
}

static ChildResult spawn_crash(const char* mode, const char* directory, int max_file_count)
{
	ChildResult result;
	memset(&result, 0, sizeof(result));
#if defined(_WIN32) || defined(_WIN64)
	char executable[1024];
	if (GetModuleFileNameA(NULL, executable, sizeof(executable)) == 0)
	{
		result.spawn_failed = 1;
		return result;
	}
	char command_line[3072];
	snprintf(command_line, sizeof(command_line), "\"%s\" --dump-child %s \"%s\" %d", executable, mode, directory, max_file_count);
	STARTUPINFOA startup_info;
	memset(&startup_info, 0, sizeof(startup_info));
	startup_info.cb = sizeof(startup_info);
	PROCESS_INFORMATION process_info;
	memset(&process_info, 0, sizeof(process_info));
	BOOL created = CreateProcessA(NULL, command_line, NULL, NULL, FALSE, 0, NULL, NULL, &startup_info, &process_info);
	if (!created)
	{
		result.spawn_failed = 1;
		return result;
	}
	DWORD wait_result = WaitForSingleObject(process_info.hProcess, 30000);
	if (wait_result == WAIT_TIMEOUT)
	{
		TerminateProcess(process_info.hProcess, 1);
		result.timed_out = 1;
	}
	else
	{
		DWORD exit_code = 0;
		GetExitCodeProcess(process_info.hProcess, &exit_code);
		result.exit_code = (int)exit_code;
	}
	CloseHandle(process_info.hThread);
	CloseHandle(process_info.hProcess);
#else
	pid_t child = fork();
	if (child < 0)
	{
		result.spawn_failed = 1;
		return result;
	}
	if (child == 0)
	{
		if (strcmp(mode, "disabled") != 0)
		{
			dump_set_directory(directory);
			dump_set_max_file_count(max_file_count);
			dump_set_enabled(1);
		}
		raise(SIGSEGV);
		_exit(99);
	}
	int status = 0;
	if (waitpid(child, &status, 0) < 0)
	{
		result.spawn_failed = 1;
		return result;
	}
	if (WIFSIGNALED(status))
	{
		result.terminated_by_signal = 1;
		result.signal_number = WTERMSIG(status);
	}
	else if (WIFEXITED(status))
	{
		result.exit_code = WEXITSTATUS(status);
	}
#endif
	return result;
}

static void check_child_crashed(const ChildResult* result, const char* label)
{
	CHECK(!result->spawn_failed, label);
	CHECK(!result->timed_out, label);
#if defined(_WIN32) || defined(_WIN64)
	CHECK(result->exit_code != 0, label);
#else
	CHECK(result->terminated_by_signal && result->signal_number == SIGSEGV, label);
#endif
}

#if !defined(_WIN32) && !defined(_WIN64)
static void verify_text_dump(const char* path, const char* kind, int crashes)
{
	char content[128 * 1024];
	FILE* file = fopen(path, "rb");
	CHECK(file != NULL, "text dump opens");
	if (!file)
	{
		return;
	}
	size_t length = fread(content, 1, sizeof(content) - 1, file);
	content[length] = 0;
	fclose(file);
	CHECK(strstr(content, "==== cbase crash dump (text v1) ====") != NULL, "text dump banner");
	CHECK(strstr(content, "KIND ") != NULL && strstr(content, kind) != NULL, "text dump kind");
	CHECK(strstr(content, "PID ") != NULL, "text dump pid");
	CHECK(strstr(content, "REGISTERS\n") != NULL, "text dump registers header");
#if defined(__x86_64__)
	CHECK(strstr(content, "RIP 0x") != NULL, "text dump RIP register");
#elif defined(__aarch64__)
	CHECK(strstr(content, "PC 0x") != NULL, "text dump PC register");
#endif
	CHECK(strstr(content, "BACKTRACE\n") != NULL, "text dump backtrace header");
	CHECK(strstr(content, "FRAME 0 0x") != NULL, "text dump frame 0");
	CHECK(strstr(content, "MAPS\n") != NULL, "text dump maps header");
#if defined(__linux__)
	CHECK(strstr(content, "r-xp") != NULL, "text dump maps content");
#endif
	CHECK(strstr(content, "==== end ====") != NULL, "text dump tail");
	if (crashes)
	{
		CHECK(strstr(content, "SIGNAL 11 (SIGSEGV)") != NULL, "text dump signal");
		CHECK(strstr(content, "ADDR 0x") != NULL, "text dump fault address");
	}
}
#endif

static void test_snapshot(void)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/snapshot%s", TEST_DIR, TEST_SUFFIX);
	dump_snapshot(path);
	CHECK(path_exists(path), "snapshot file exists");
#if defined(_WIN32) || defined(_WIN64)
	unsigned char magic[4] = { 0 };
	FILE* file = fopen(path, "rb");
	if (file)
	{
		fread(magic, 1, 4, file);
		fclose(file);
	}
	CHECK(memcmp(magic, "MDMP", 4) == 0, "snapshot minidump magic");
#else
	verify_text_dump(path, "SNAPSHOT", 0);
#endif
	clean_files(TEST_DIR);
}

static void test_disabled_by_default(void)
{
	clean_files(TEST_DIR);
	ChildResult result = spawn_crash("disabled", TEST_DIR, 500);
#if defined(_WIN32) || defined(_WIN64)
	check_child_crashed(&result, "disabled child crashed");
#else
	/* 关掉转储后进程按系统默认动作死亡；ASan 等运行时会接管 SIGSEGV 并改为非 0 退出 */
	CHECK(!result.spawn_failed, "disabled child spawned");
	CHECK(!result.timed_out, "disabled child finished");
	CHECK(result.terminated_by_signal || result.exit_code != 0, "disabled child crashed");
#endif
	CHECK(count_files(TEST_DIR) == 0, "no dump when disabled");
}

static void test_crash_auto_dump(void)
{
	clean_files(TEST_DIR);
	ChildResult result = spawn_crash("crash", TEST_DIR, 500);
	check_child_crashed(&result, "crash child crashed");
	CHECK(count_files(TEST_DIR) == 1, "crash writes exactly one dump");
	char name[256] = { 0 };
	if (find_first_file(TEST_DIR, name, sizeof(name)) == 0)
	{
		CHECK(strlen(name) == 14 + strlen(TEST_SUFFIX), "dump file name length 14+suffix");
		int digits = 1;
		for (int i = 0; i < 14; i++)
		{
			if (name[i] < '0' || name[i] > '9')
			{
				digits = 0;
			}
		}
		CHECK(digits, "dump file name timestamp digits");
		CHECK(strcmp(name + 14, TEST_SUFFIX) == 0, "dump file suffix");
		char path[512];
		snprintf(path, sizeof(path), "%s/%s", TEST_DIR, name);
		CHECK(path_exists(path), "dump file exists");
#if defined(_WIN32) || defined(_WIN64)
		unsigned char magic[4] = { 0 };
		FILE* file = fopen(path, "rb");
		if (file)
		{
			fread(magic, 1, 4, file);
			fclose(file);
		}
		CHECK(memcmp(magic, "MDMP", 4) == 0, "crash minidump magic");
#else
		verify_text_dump(path, "CRASH", 1);
#endif
	}
	clean_files(TEST_DIR);
}

static void test_rotation(void)
{
	clean_files(TEST_DIR);
	char fake_old[512];
	char fake_new[512];
	snprintf(fake_old, sizeof(fake_old), "%s/20000101000000%s", TEST_DIR, TEST_SUFFIX);
	snprintf(fake_new, sizeof(fake_new), "%s/20000101000001%s", TEST_DIR, TEST_SUFFIX);
	write_small_file(fake_old, "old");
	write_small_file(fake_new, "old");
	ChildResult result = spawn_crash("crash", TEST_DIR, 2);
	check_child_crashed(&result, "rotation child crashed");
	CHECK(count_files(TEST_DIR) == 2, "rotation keeps max count files");
	CHECK(!path_exists(fake_old), "rotation removed oldest file");
	CHECK(path_exists(fake_new), "rotation kept newer old file");
	clean_files(TEST_DIR);
}

static void test_unlimited(void)
{
	clean_files(TEST_DIR);
	char fake_old[512];
	snprintf(fake_old, sizeof(fake_old), "%s/20000101000000%s", TEST_DIR, TEST_SUFFIX);
	write_small_file(fake_old, "old");
	ChildResult result = spawn_crash("crash", TEST_DIR, 0);
	check_child_crashed(&result, "unlimited child crashed");
	CHECK(count_files(TEST_DIR) == 2, "count<=0 does not delete old files");
	CHECK(path_exists(fake_old), "unlimited keeps old file");
	clean_files(TEST_DIR);
}

static void test_nested_directory(void)
{
	clean_files(TEST_NESTED);
	remove_dir(TEST_NESTED);
	remove_dir("dump_test_tmp/n1");
	ChildResult result = spawn_crash("crash", TEST_NESTED, 500);
	check_child_crashed(&result, "nested child crashed");
	CHECK(count_files(TEST_NESTED) == 1, "nested directories auto-created");
	clean_files(TEST_NESTED);
	remove_dir(TEST_NESTED);
	remove_dir("dump_test_tmp/n1");
}

int main(int argc, char** argv)
{
	if (argc >= 3 && strcmp(argv[1], "--dump-child") == 0)
	{
		const char* mode = argv[2];
		const char* directory = argc > 3 ? argv[3] : TEST_DIR;
		int max_file_count = argc > 4 ? atoi(argv[4]) : 500;
#if !defined(_WIN32) && !defined(_WIN64)
		struct rlimit core_limit = { 0, 0 };
		setrlimit(RLIMIT_CORE, &core_limit);
#if defined(__linux__)
		prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); /* 不在系统 core_pattern 管道（apport）上浪费时间 */
#endif
#endif
		if (strcmp(mode, "disabled") != 0)
		{
			dump_set_directory(directory);
			dump_set_max_file_count(max_file_count);
			dump_set_enabled(1);
		}
#if defined(_WIN32) || defined(_WIN64)
		RaiseException(0xC0000005u, 0, 0, NULL);
#else
		raise(SIGSEGV);
#endif
		_exit(99);
	}
#if defined(_WIN32) || defined(_WIN64)
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
	ensure_dir(TEST_DIR);
	clean_files(TEST_DIR);
	remove_dir(TEST_NESTED);
	remove_dir("dump_test_tmp/n1");

	test_snapshot();
	test_disabled_by_default();
	test_crash_auto_dump();
	test_rotation();
	test_unlimited();
	test_nested_directory();

	clean_files(TEST_DIR);
	remove_dir(TEST_DIR);
	if (g_failures == 0)
	{
		printf("DUMP-OK\n");
		return 0;
	}
	printf("DUMP-FAILED (%d)\n", g_failures);
	return 1;
}
