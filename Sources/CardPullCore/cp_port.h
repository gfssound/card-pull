/* Portability between macOS, Linux and Windows (MinGW-w64) for the CardPull core.
   Paths are UTF-8 everywhere; on Windows the app's manifest sets the UTF-8 code page,
   and '/' works as a separator. */
#ifndef CP_PORT_H
#define CP_PORT_H
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
typedef struct _stat64 cp_stat_t;
#define cp_stat(p, s)        _stat64((p), (s))
#define cp_fseek(f, off, wh) _fseeki64((f), (__int64)(off), (wh))
#define cp_mkdir(p)          _mkdir(p)
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
void *cp__memmem(const void *h, size_t hl, const void *n, size_t nl);
#define memmem cp__memmem
#else
typedef struct stat cp_stat_t;
#define cp_stat(p, s)        stat((p), (s))
#define cp_fseek(f, off, wh) fseeko((f), (off_t)(off), (wh))
#define cp_mkdir(p)          mkdir((p), 0755)
#endif

/* 1 if both paths name the same existing file. */
int cp__same_file(const char *a, const char *b);
#define CP_IS_SEP(c) ((c) == '/' || (c) == '\\')

/* Threads, for converting several takes at once. */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
typedef HANDLE           cp_thread;
typedef CRITICAL_SECTION cp_mutex;
#define cp_mutex_init(m)     InitializeCriticalSection(m)
#define cp_mutex_lock(m)     EnterCriticalSection(m)
#define cp_mutex_unlock(m)   LeaveCriticalSection(m)
#define cp_mutex_destroy(m)  DeleteCriticalSection(m)
static inline int cp_ncpu(void) { SYSTEM_INFO si; GetSystemInfo(&si); return (int)si.dwNumberOfProcessors; }
#else
#include <pthread.h>
#include <unistd.h>
typedef pthread_t        cp_thread;
typedef pthread_mutex_t  cp_mutex;
#define cp_mutex_init(m)     pthread_mutex_init((m), NULL)
#define cp_mutex_lock(m)     pthread_mutex_lock(m)
#define cp_mutex_unlock(m)   pthread_mutex_unlock(m)
#define cp_mutex_destroy(m)  pthread_mutex_destroy(m)
static inline int cp_ncpu(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1; }
#endif
int  cp__thread_start(cp_thread *t, void *(*fn)(void *), void *arg);
void cp__thread_join(cp_thread t);

#endif
