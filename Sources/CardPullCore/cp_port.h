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
#endif
