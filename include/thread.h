/***********************************************************************************************************************
 * Copyright (C): 2025-2025, codeofcc. All rights reserved.
 * @file : thread.h
 * @brief : 通用线程类封装，在Windows上使用win32api，其他平台使用pthread。
 * @author : codeofcc
 * @email :
 * @version : 1.0.0
 * @date : 2025/6/6 16:34:27
******************************************************************************************************************/
#ifndef THREAD_H
#define THREAD_H

#ifdef __cplusplus
extern "C" {
#endif
#ifdef _WIN32
#ifndef _WIN32_WINNT
//使用mingw编译时需要此定义。
#define _WIN32_WINNT 0x0600
#endif
#include <windows.h>
#include <synchapi.h>
/// @brief 线程句柄
typedef HANDLE Thread;
/// @brief 线程回调的返回定义，仅作为函数定义，不能作为类型。
#define TINT int WINAPI
/**
 * @brief 创建线程
 * @param thread 线程句柄,类型为Thread*
 * @param callback 回调方法，格式：TINT thread_callback(void* arg);  thread_callback中的返回类型是整型int，不同平台长度不同所以只能统一为int。
 * @param arg 回调参数,类型为void*
 * @return 0成功，其他值失败
 */
#define thread_create(thread, callback, arg) (*(thread) = CreateThread(NULL, 0,(LPTHREAD_START_ROUTINE)callback,arg, 0, NULL))==0
 /**
  * @brief 等待线程结束，结束后会销毁线程句柄
  * @param thread 线程句柄,类型为Thread
  * @param ret 返回值，类型未int*
  * @return 0成功，其他值失败
  */
#define thread_join(thread,ret) do { WaitForSingleObject(thread, INFINITE); if(ret) GetExitCodeThread(thread, (LPDWORD)(ret)); CloseHandle(thread); } while(0)
  /**
   * @brief 分离线程，会销毁线程句柄，但线程依然执行
   * @param thread 线程句柄,类型为Thread
   * @return 0成功，其他值失败
   */
#define thread_detach(thread) CloseHandle(thread)==0
   /**
	* @brief 获取当前线程id
	* @return 线程id，类型为unsigned long
	*/
#define thread_self_id() (unsigned long)GetCurrentThreadId()
	/**
	 * @brief 休眠当前线程
	 * @param ms 毫秒数
	 * @return void无返回
	 */
#define thread_sleep(ms) Sleep(ms)
	 /// @brief 互斥变量
typedef CRITICAL_SECTION Mutex;
/**
 * @brief 创建互斥变量
 * @param mtx 互斥变量，类型为Mutex*
 * @return void无返回
 */
#define mutex_create(mtx) InitializeCriticalSection(mtx)
 /**
  * @brief 销毁互斥变量
  * @param mtx 互斥变量，类型为Mutex*
  * @return void无返回
  */
#define mutex_destroy(mtx) DeleteCriticalSection(mtx)
  /**
   * @brief 加锁
   * @param mtx 互斥变量，类型为Mutex*
   * @return void无返回
   */
#define mutex_lock(mtx)  EnterCriticalSection(mtx)
   /**
	* @brief 尝试加锁
	* @param mtx 互斥变量，类型为Mutex*
	* @return BOOL 成功返回1，失败返回0
	*/
#define mutex_trylock(mtx)  TryEnterCriticalSection(mtx)
	/**
	 * @brief 解锁
	 * @param mtx 互斥变量，类型为Mutex*
	 * @return void无返回
	 */
#define mutex_unlock(mtx)  LeaveCriticalSection(mtx)
	 /// @brief 信号量
typedef HANDLE Sema;
/**
 * @brief 创建信号量
 * @param sem 信号量，类型为Sem*
 * @param initial 初始值，类型为int
 * @return 0成功，其他值失败
 */
#define sema_create(sem, initial) (*(sem) = CreateSemaphore(NULL, initial, LONG_MAX, NULL))==0
 /**
  * @brief 销毁信号量
  * @param sem 信号量，类型为Sem*
  * @return void无返回
  */
#define sema_destroy(sem)  CloseHandle(*sem)
  /**
   * @brief 等待信号量
   * @param sem 信号量，类型为Sem*
   * @return 0成功，其他值失败
   */
#define sema_wait(sem)  WaitForSingleObject(*sem, INFINITE)
   /**
	* @brief 尝试等待信号量
	* @param sem 信号量，类型为Sem*
	* @return 1成功，0失败
	*/
#define sema_trywait(sem)  WaitForSingleObject(*sem, 0)==0
	/**
	 * @brief 等待信号量，带超时时间
	 * @param sem 信号量，类型为Sem*
	 * @param ms 超时时间，相对时间，单位毫秒,类型为int
	 * @param ret 返回值，0成功，其他值失败。类型为int*
	 * @return void无返回
	 */
#define sema_wait_time(sem,ms,ret) *(ret)=WaitForSingleObject(*sem, ms)
	 /**
	  * @brief 释放信号量
	  * @param sem 信号量，类型为Sem*
	  * @return void无返回
	  */
#define sema_post(sem)  ReleaseSemaphore(*sem, 1, NULL)
	  /// @brief 条件变量
typedef CONDITION_VARIABLE Cond;
/**
 * @brief 创建条件变量
 * @param cond 条件变量，类型为Cond*
 * @return 0成功，其他值失败
 */
#define cond_create(cond) InitializeConditionVariable(cond)
 /**
  * @brief 销毁条件变量
  * @param cond 条件变量，类型为Cond*
  * @return void无返回
  */
#define cond_destroy(cond) WakeAllConditionVariable(cond)
  /**
   * @brief 等待条件变量
   * @param cond 条件变量，类型为Cond*
   * @param mtx 互斥变量，类型为Mutex*
   * @return 0成功，其他值失败
   */
#define cond_wait(cond, mtx) SleepConditionVariableCS(cond, mtx, INFINITE)==0
   /**
	* @brief 等待条件变量，带超时时间
	* @param cond 条件变量，类型为Cond*
	* @param mtx 互斥变量，类型为Mutex*
	* @param ms 超时时间，相对时间，单位毫秒,类型为int
	* @param ret 返回值，0成功，其他值失败。类型为int*
	* @return void无返回
	*/
#define cond_wait_time(cond, mtx,ms,ret) *(ret)=SleepConditionVariableCS(cond, mtx, ms)==0
	/**
	 * @brief 释放条件变量
	 * @param cond 条件变量，类型为Cond*
	 * @return void无返回
	 */
#define cond_post(cond) WakeConditionVariable(cond)
	 /**
	  * @brief 释放条件变量,广播
	  * @param cond 条件变量，类型为Cond*
	  * @return void无返回
	  */
#define cond_broadcast(cond) WakeAllConditionVariable(cond)
	  /// @brief 读写锁
typedef SRWLOCK RWMutex;
/**
 * @brief 初始化读写锁
 * @param mtx 读写锁变量，类型为RWMutex*
 * @return void无返回
 */
#define rwmutex_create(mtx) InitializeSRWLock(mtx)
 /**
  * @brief 销毁读写锁
  * @param mtx 读写锁变量，类型为RWMutex*
  * @return void无返回
  */
#define rwmutex_destroy(mtx) do { (void)(mtx); } while(0)
  /**
   * @brief 获取写锁，阻塞直到获取锁为止
   * @param mtx 读写锁变量，类型为RWMutex*
   * @return void无返回
   */
#define rwmutex_lock(mtx)  AcquireSRWLockExclusive(mtx)
   /**
	* @brief 尝试获取写锁，不阻塞
	* @param mtx 读写锁变量，类型为RWMutex*
	* @return BOOL 成功返回1，失败返回0
	*/
#define rwmutex_trylock(mtx)  TryAcquireSRWLockExclusive(mtx)
	/**
	 * @brief 释放写锁
	 * @param mtx 读写锁变量，类型为RWMutex*
	 * @return void无返回
	 */
#define rwmutex_unlock(mtx)  ReleaseSRWLockExclusive(mtx)
	 /**
	  * @brief 获取读锁，阻塞直到获取锁为止
	  * @param mtx 读写锁变量，类型为RWMutex*
	  * @return void无返回
	  */
#define rwmutex_read_lock(mtx)  AcquireSRWLockShared(mtx)
	  /**
	   * @brief 尝试获取读锁，不阻塞
	   * @param mtx 读写锁变量，类型为RWMutex*
	   * @return BOOL 成功返回1，失败返回0
	   */
#define rwmutex_read_trylock(mtx)  TryAcquireSRWLockShared(mtx)
	   /**
		* @brief 释放读锁
		* @param mtx 读写锁变量，类型为RWMutex*
		* @return void无返回
		*/
#define rwmutex_read_unlock(mtx)  ReleaseSRWLockShared(mtx)
#else
#include <pthread.h>
#include <sys/time.h>
#include <semaphore.h>
#include <stdint.h>
typedef pthread_t Thread;
#define TINT intptr_t
#define thread_create(tid, callback, arg) pthread_create(tid, 0, (void*(*)(void*))callback, arg)
#define thread_join(tid,ret) do { intptr_t retval; pthread_join(tid, (void**)&retval); if (ret) { *(int*)ret = (int)retval; } } while(0)
#define thread_detach(tid) pthread_detach(tid)
#define thread_self_id() (unsigned long)pthread_self()
#define thread_sleep(ms) do { struct timeval delay = {(ms) / 1000, ((ms) % 1000) * 1000}; select(0, 0, 0, 0, &delay); } while(0)   
typedef pthread_mutex_t Mutex;
#define mutex_create(mtx) do { pthread_mutexattr_t attr; pthread_mutexattr_init(&attr); pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(mtx, &attr); } while(0)
#define mutex_destroy(mtx) pthread_mutex_destroy(mtx)
#define mutex_lock(mtx)  pthread_mutex_lock(mtx)
#define mutex_trylock(mtx)  pthread_mutex_trylock(mtx)==0
#define mutex_unlock(mtx)  pthread_mutex_unlock(mtx)      
/* macOS 无 POSIX sem_timedwait（Apple 从未实现，链接必炸 undefined symbol），
 * 信号量统一改走 GCD dispatch_semaphore（libSystem 系统库，零第三方依赖）。
 * 超时口径为相对时间（dispatch_time(NOW,ns)），与 Win32 WaitForSingleObject
 * 同口径，天然免疫系统时间阶跃；返回值 0 成功/非 0 失败，与 POSIX 一致。 */
#if defined(__APPLE__)
#include <dispatch/dispatch.h>
typedef dispatch_semaphore_t Sema;
#define sema_create(sem, initial) (*(sem) = dispatch_semaphore_create(initial)) == NULL
#define sema_destroy(sem)  dispatch_release(*(sem))
#define sema_wait(sem)  dispatch_semaphore_wait(*(sem), DISPATCH_TIME_FOREVER)
#define sema_trywait(sem)  dispatch_semaphore_wait(*(sem), DISPATCH_TIME_NOW)==0
#define sema_wait_time(sem,ms,ret) *(ret)=dispatch_semaphore_wait(*(sem), dispatch_time(DISPATCH_TIME_NOW, (int64_t)(ms) * 1000000LL))
#define sema_post(sem)  dispatch_semaphore_signal(*(sem))
#else
typedef sem_t Sema;
#define sema_create(sem, initial) sem_init(sem, 0, initial)
#define sema_destroy(sem)  sem_destroy(sem)
#define sema_wait(sem)  sem_wait(sem)
#define sema_trywait(sem)  sem_trywait(sem)==0
/* 超时口径分平台：glibc>=2.30 且定义了 _GNU_SOURCE 时走
 * sem_clockwait(CLOCK_MONOTONIC)，免疫系统时间阶跃（NTP 校正、手动改时、
 * 休眠恢复校时）造成的超时漂移（回拨多等、前拨提前超时）；
 * 其余平台（musl、未定义 _GNU_SOURCE 的 glibc）退回 POSIX
 * sem_timedwait(CLOCK_REALTIME)。_GNU_SOURCE 守卫保证 sem_clockwait
 * 声明可见，gcc14+ 不会因隐式声明报错。 */
#if defined(__GLIBC__) && defined(_GNU_SOURCE) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 30))
#define sema_wait_time(sem,ms,ret)  { struct timespec time;clock_gettime(CLOCK_MONOTONIC, &time); time.tv_sec += (ms / 1000);time.tv_nsec+=((ms % 1000)) * 1000000; if (time.tv_nsec >= 1000000000) { time.tv_sec += 1; time.tv_nsec -= 1000000000; } *(ret)=sem_clockwait(sem, CLOCK_MONOTONIC, &time);}
#else
#define sema_wait_time(sem,ms,ret)  { struct timespec time;clock_gettime(CLOCK_REALTIME, &time); time.tv_sec += (ms / 1000);time.tv_nsec+=((ms % 1000)) * 1000000; if (time.tv_nsec >= 1000000000) { time.tv_sec += 1; time.tv_nsec -= 1000000000; } *(ret)=sem_timedwait(sem, &time);}
#endif
#define sema_post(sem)  sem_post(sem)
#endif /* __APPLE__ */
typedef pthread_cond_t Cond;
/* 条件变量超时口径：Linux（glibc>=2.3.3/musl）在创建时挂 CLOCK_MONOTONIC，
 * cond_wait_time 用同一口径计算绝对期限——免疫系统时间阶跃（NTP 校正/手动改时）。
 * macOS 无 pthread_condattr_setclock（cond 恒为 REALTIME 口径），但改用
 * pthread_cond_timedwait_relative_np 相对超时——效果等同 Linux MONOTONIC 分支，
 * 同样免疫墙钟阶跃；cond_create 保持默认初始化即可。Win32 为相对超时免疫。
 * 两处必须在同一分支：abstime 口径必须匹配 condattr 时钟，否则超时语义错乱。 */
#if defined(__linux__)
#define CBASE_COND_MONOTONIC 1
#endif
#if defined(CBASE_COND_MONOTONIC)
#define cond_create(cond) do { \
    pthread_condattr_t _cattr; pthread_condattr_init(&_cattr); \
    pthread_condattr_setclock(&_cattr, CLOCK_MONOTONIC); \
    pthread_cond_init(cond, &_cattr); pthread_condattr_destroy(&_cattr); \
} while(0)
#else
#define cond_create(cond) pthread_cond_init(cond,0)
#endif
#define cond_destroy(cond) pthread_cond_destroy(cond)
#define cond_wait(cond, mtx) pthread_cond_wait(cond, mtx)
#if defined(CBASE_COND_MONOTONIC)
#define cond_wait_time(cond, mtx,ms,ret)  { struct timespec time;clock_gettime(CLOCK_MONOTONIC, &time); time.tv_sec += (ms / 1000);time.tv_nsec+=((ms % 1000)) * 1000000; if (time.tv_nsec >= 1000000000) { time.tv_sec += 1; time.tv_nsec -= 1000000000; } *(ret)=pthread_cond_timedwait(cond, mtx,&time);}
#elif defined(__APPLE__)
/* 相对超时（不取 now，不涉及任何时钟），Apple 文档化 API。 */
#define cond_wait_time(cond, mtx,ms,ret)  { struct timespec time; time.tv_sec = (ms / 1000);time.tv_nsec=((ms % 1000)) * 1000000; *(ret)=pthread_cond_timedwait_relative_np(cond, mtx,&time);}
#else
#define cond_wait_time(cond, mtx,ms,ret)  { struct timespec time;clock_gettime(CLOCK_REALTIME, &time); time.tv_sec += (ms / 1000);time.tv_nsec+=((ms % 1000)) * 1000000; if (time.tv_nsec >= 1000000000) { time.tv_sec += 1; time.tv_nsec -= 1000000000; } *(ret)=pthread_cond_timedwait(cond, mtx,&time);}
#endif
#define cond_post(cond) pthread_cond_signal(cond)
#define cond_broadcast(cond) pthread_cond_broadcast(cond)
typedef pthread_rwlock_t RWMutex;
#define rwmutex_create(mtx) pthread_rwlock_init(mtx,0)
#define rwmutex_destroy(mtx) pthread_rwlock_destroy(mtx)
#define rwmutex_lock(mtx)  pthread_rwlock_wrlock(mtx)
#define rwmutex_trylock(mtx)  pthread_rwlock_trywrlock(mtx)==0
#define rwmutex_unlock(mtx)  pthread_rwlock_unlock(mtx)
#define rwmutex_read_lock(mtx)  pthread_rwlock_rdlock(mtx)
#define rwmutex_read_trylock(mtx)  pthread_rwlock_tryrdlock(mtx)==0
#define rwmutex_read_unlock(mtx)  pthread_rwlock_unlock(mtx)
#endif

#ifdef __cplusplus
}
#endif

#endif
