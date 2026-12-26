/*
 * _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * The POSIX layer Silkie is built on when it targets Windows. The build
 * force-includes this header into every C translation unit and puts the
 * directory holding it first on the include path, so that <unistd.h>,
 * <pthread.h>, <poll.h> and friends resolve to the small headers next to it.
 * Each of those declares only what Silkie uses, implemented on Win32 in
 * kitty/win32_posix.c.
 *
 * Only clang targeting the MSVC ABI is supported: the code base relies on
 * GNU C extensions (statement expressions, __attribute__((cleanup)),
 * __typeof__) that MSVC does not have.
 *
 * Conventions:
 *  - Paths are UTF-8. The launcher's manifest makes UTF-8 the process code
 *    page, so the narrow CRT and Win32 functions take UTF-8.
 *  - Files are always opened in binary mode; POSIX has no text mode.
 *  - Only sockets can be polled. Everything kitty polls (child terminals,
 *    wakeup and signal pipes, remote control peers) is a socket on Windows;
 *    see win32_posix.c for how ConPTY pipes are bridged onto sockets. A
 *    socket handle is stored in an int: Windows guarantees that only the low
 *    32 bits of a kernel handle are significant, so that 32 and 64 bit
 *    processes can share them.
 *  - Signals other than those the CRT raises do not exist. kitty's signal
 *    pipe is written to by the process layer instead: SIGCHLD when a child
 *    exits, SIGINT/SIGTERM/SIGHUP for console control events.
 */

#pragma once

#ifndef _WIN32
#error "_kitty_posix.h is only for Windows builds"
#endif
#ifndef __clang__
#error "Silkie on Windows must be built with clang (the GNU or clang-cl driver), not MSVC's cl.exe"
#endif

// Keep the CRT from declaring its own POSIX-named functions (open, read,
// off_t, ...): this layer declares them with POSIX types and semantics.
#ifndef _CRT_DECLARE_NONSTDC_NAMES
#define _CRT_DECLARE_NONSTDC_NAMES 0
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif
#ifndef _CRT_NONSTDC_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS 1
#endif
#ifndef _WIN32_WINNT
// Windows 10 1809: the first release with ConPTY and AF_UNIX sockets
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN 1
#endif
#ifndef NOMINMAX
#define NOMINMAX 1
#endif

// M_PI and friends
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES 1
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <limits.h>
#include <io.h>
#include <direct.h>
#include <process.h>
#include <malloc.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <time.h>
// Before simde: its fences use the C11 atomics
#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KITTY_POSIX_API extern

// Types {{{
#ifndef KITTY_POSIX_TYPES_DEFINED
#define KITTY_POSIX_TYPES_DEFINED
typedef intptr_t ssize_t;
// Same definition as Python's pyconfig.h, C11 allows the repetition
typedef int pid_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef int mode_t;
typedef int64_t off_t;
typedef int64_t blkcnt_t;
typedef unsigned int useconds_t;
typedef int clockid_t;
typedef uint64_t dev_t;
typedef uint64_t ino_t;
#endif
#ifndef SSIZE_MAX
#define SSIZE_MAX INTPTR_MAX
#endif
#ifndef PATH_MAX
// Not a limit Silkie imposes: the size MAX_PATH-style buffers in upstream code
// are given. Windows paths can be longer (\\?\ paths up to 32767 UTF-16 units);
// code that builds paths of arbitrary length must allocate.
#define PATH_MAX 4096
#endif
// }}}

// Errors {{{
// The CRT's errno.h lacks some POSIX values that Winsock errors map to.
#ifndef EWOULDBLOCK
#define EWOULDBLOCK EAGAIN
#endif
// }}}

// open() and friends {{{
#ifndef O_RDONLY
#define O_RDONLY _O_RDONLY
#define O_WRONLY _O_WRONLY
#define O_RDWR _O_RDWR
#define O_APPEND _O_APPEND
#define O_CREAT _O_CREAT
#define O_TRUNC _O_TRUNC
#define O_EXCL _O_EXCL
#endif
#ifndef O_BINARY
#define O_BINARY _O_BINARY
#endif
#define O_CLOEXEC _O_NOINHERIT
// Only meaningful for sockets, see fcntl()
#define O_NONBLOCK 0x10000000
#define O_NOFOLLOW 0
#define O_DIRECTORY 0
#define O_NOCTTY 0
#define O_NOATIME 0
#define O_ACCMODE (O_RDONLY | O_WRONLY | O_RDWR)
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define FD_CLOEXEC 1
#define AT_FDCWD (-100)

#define S_IRUSR _S_IREAD
#define S_IWUSR _S_IWRITE
#define S_IXUSR _S_IEXEC
#define S_IRWXU (S_IRUSR | S_IWUSR | S_IXUSR)
#define S_IRGRP 0
#define S_IWGRP 0
#define S_IXGRP 0
#define S_IRWXG 0
#define S_IROTH 0
#define S_IWOTH 0
#define S_IXOTH 0
#define S_IRWXO 0
#ifndef S_IFMT
#define S_IFMT _S_IFMT
#define S_IFDIR _S_IFDIR
#define S_IFREG _S_IFREG
#define S_IFCHR _S_IFCHR
#endif
#define S_IFIFO _S_IFIFO
#define S_IFLNK 0xA000
#define S_IFSOCK 0xC000
#define S_ISDIR(m) (((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m) (((m) & S_IFMT) == S_IFREG)
#define S_ISCHR(m) (((m) & S_IFMT) == S_IFCHR)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISLNK(m) (((m) & S_IFMT) == S_IFLNK)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

// POSIX's struct stat, filled from the file's handle: st_ino and st_dev are the
// file index and volume serial number, so they identify a file as on POSIX.
// The CRT's own struct stat (not declared, see _CRT_DECLARE_NONSTDC_NAMES) has
// a 32 bit st_size.
struct stat {
    uint64_t st_dev, st_ino, st_rdev;
    unsigned int st_mode, st_nlink;
    uid_t st_uid;
    gid_t st_gid;
    off_t st_size;
    int64_t st_blksize, st_blocks;
    struct timespec st_atim, st_mtim, st_ctim;
};
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec
KITTY_POSIX_API int stat(const char *path, struct stat *st);
KITTY_POSIX_API int fstat(int fd, struct stat *st);
#define lstat stat
KITTY_POSIX_API FILE *kitty_fopen(const char *path, const char *mode);
#define fopen kitty_fopen

KITTY_POSIX_API int kitty_posix_open(const char *path, int flags, int mode);
static inline int
open(const char *path, int flags, ...) {
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    return kitty_posix_open(path, flags, mode);
}
static inline int
openat(int dirfd, const char *path, int flags, ...) {
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    if (dirfd != AT_FDCWD) {
        errno = ENOSYS;
        return -1;
    }
    return kitty_posix_open(path, flags, mode);
}
KITTY_POSIX_API int fcntl(int fd, int cmd, ...);
// }}}

// unistd {{{
// Reads and writes go to the CRT for file descriptors. A single CRT call
// transfers at most INT_MAX bytes; POSIX allows a short transfer, which callers
// already handle.
static inline ssize_t
kitty_posix_clamp_io(size_t n) {
    return n > INT_MAX ? INT_MAX : (ssize_t)n;
}
static inline ssize_t
read(int fd, void *buf, size_t n) {
    return _read(fd, buf, (unsigned)kitty_posix_clamp_io(n));
}
static inline ssize_t
write(int fd, const void *buf, size_t n) {
    return _write(fd, buf, (unsigned)kitty_posix_clamp_io(n));
}
static inline int
close(int fd) {
    return _close(fd);
}
static inline off_t
lseek(int fd, off_t offset, int whence) {
    return _lseeki64(fd, offset, whence);
}
static inline int
dup(int fd) {
    return _dup(fd);
}
static inline int
dup2(int a, int b) {
    return _dup2(a, b) == 0 ? b : -1;
}
static inline int
isatty(int fd) {
    return _isatty(fd);
}
KITTY_POSIX_API int unlink(const char *path);
KITTY_POSIX_API int rmdir(const char *path);
KITTY_POSIX_API int chdir(const char *path);
KITTY_POSIX_API char *getcwd(char *buf, size_t sz);
#define F_OK 0
#define W_OK 2
#define R_OK 4
#define X_OK 0  // Windows has no execute permission bit, existence is checked
KITTY_POSIX_API int access(const char *path, int mode);
static inline pid_t
getpid(void) {
    return _getpid();
}
static inline int
fsync(int fd) {
    return _commit(fd);
}
#define fdatasync fsync
KITTY_POSIX_API int ftruncate(int fd, off_t length);
KITTY_POSIX_API ssize_t pread(int fd, void *buf, size_t n, off_t offset);
KITTY_POSIX_API ssize_t pwrite(int fd, const void *buf, size_t n, off_t offset);
KITTY_POSIX_API pid_t getppid(void);
// POSIX rename() replaces an existing destination, the CRT's fails
KITTY_POSIX_API int rename_posix(const char *src, const char *dest);
#define rename rename_posix
// Windows has no numeric user ids. Silkie uses them to recognise its own
// user's processes and sockets; the process layer does that with tokens.
static inline uid_t
getuid(void) {
    return 0;
}
static inline uid_t
geteuid(void) {
    return 0;
}
static inline gid_t
getgid(void) {
    return 0;
}
static inline gid_t
getegid(void) {
    return 0;
}
KITTY_POSIX_API int usleep(useconds_t usec);
KITTY_POSIX_API unsigned int sleep(unsigned int seconds);
KITTY_POSIX_API long sysconf(int name);
#define _SC_PAGESIZE 1
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_NPROCESSORS_ONLN 2
#define _SC_OPEN_MAX 3
KITTY_POSIX_API ssize_t readlink(const char *path, char *buf, size_t sz);
KITTY_POSIX_API int mkstemp(char *template_);
KITTY_POSIX_API int mkostemp(char *template_, int flags);
KITTY_POSIX_API char *realpath(const char *path, char *resolved);
KITTY_POSIX_API int mkdir_posix(const char *path, mode_t mode);
#define mkdir(path, mode) mkdir_posix(path, mode)
KITTY_POSIX_API int mkdirat(int dirfd, const char *path, mode_t mode);
KITTY_POSIX_API int lockf(int fd, int function, off_t size);
KITTY_POSIX_API int symlink(const char *target, const char *path);
KITTY_POSIX_API int symlinkat(const char *target, int dirfd, const char *path);
// The console is the controlling terminal
#define L_ctermid 8
static inline char *
ctermid(char *buf) {
    static char con[] = "CONIN$";
    if (!buf) return con;
    memcpy(buf, con, sizeof(con));
    return buf;
}
#define F_ULOCK 0
#define F_LOCK 1
#define F_TLOCK 2
#define F_TEST 3
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
// }}}

// stdlib and string {{{
static inline char *
strdup(const char *s) {
    return _strdup(s);
}
static inline char *
strndup(const char *s, size_t n) {
    size_t len = strnlen(s, n);
    char *ans = malloc(len + 1);
    if (ans) {
        memcpy(ans, s, len);
        ans[len] = 0;
    }
    return ans;
}
static inline int
strcasecmp(const char *a, const char *b) {
    return _stricmp(a, b);
}
static inline int
strncasecmp(const char *a, const char *b, size_t n) {
    return _strnicmp(a, b, n);
}
static inline char *
strtok_r(char *s, const char *delim, char **saveptr) {
    return strtok_s(s, delim, saveptr);
}
static inline int
setenv(const char *name, const char *value, int overwrite) {
    if (!overwrite && getenv(name)) return 0;
    return _putenv_s(name, value) == 0 ? 0 : -1;
}
static inline int
unsetenv(const char *name) {
    return _putenv_s(name, "") == 0 ? 0 : -1;
}
static inline int
fileno(FILE *f) {
    return _fileno(f);
}
static inline FILE *
fdopen(int fd, const char *mode) {
    return _fdopen(fd, mode);
}
static inline FILE *
popen(const char *cmd, const char *mode) {
    return _popen(cmd, mode);
}
static inline int
pclose(FILE *f) {
    return _pclose(f);
}
// Memory from posix_memalign() must be released with free_aligned(): the CRT
// keeps aligned blocks in a different heap from malloc()'s.
static inline int
posix_memalign(void **ans, size_t alignment, size_t size) {
    *ans = _aligned_malloc(size ? size : 1, alignment);
    return *ans ? 0 : ENOMEM;
}
#define free_aligned _aligned_free
static inline int
vasprintf(char **ans, const char *fmt, va_list ap) {
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n < 0) return -1;
    *ans = malloc((size_t)n + 1);
    if (!*ans) return -1;
    return vsnprintf(*ans, (size_t)n + 1, fmt, ap);
}
static inline int
asprintf(char **ans, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vasprintf(ans, fmt, ap);
    va_end(ap);
    return n;
}
static inline void
explicit_bzero(void *p, size_t n) {
    volatile unsigned char *q = p;
    while (n--) *q++ = 0;
}
KITTY_POSIX_API void *memmem(const void *haystack, size_t hlen, const void *needle, size_t nlen);
// }}}

// time {{{
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define CLOCK_MONOTONIC_RAW 4
#define CLOCK_BOOTTIME 7
#define CLOCK_PROCESS_CPUTIME_ID 2
#define CLOCK_THREAD_CPUTIME_ID 3
KITTY_POSIX_API int clock_gettime(clockid_t clock, struct timespec *ts);
KITTY_POSIX_API int nanosleep(const struct timespec *req, struct timespec *rem);
static inline struct tm *
localtime_r(const time_t *t, struct tm *result) {
    return localtime_s(result, t) == 0 ? result : NULL;
}
static inline struct tm *
gmtime_r(const time_t *t, struct tm *result) {
    return gmtime_s(result, t) == 0 ? result : NULL;
}
// }}}

// locales {{{
#include <locale.h>
typedef _locale_t locale_t;
// The masks select categories in newlocale(); the CRT's _create_locale() takes one category
#define LC_CTYPE_MASK (1 << LC_CTYPE)
#define LC_NUMERIC_MASK (1 << LC_NUMERIC)
#define LC_TIME_MASK (1 << LC_TIME)
#define LC_COLLATE_MASK (1 << LC_COLLATE)
#define LC_MONETARY_MASK (1 << LC_MONETARY)
#define LC_ALL_MASK (LC_CTYPE_MASK | LC_NUMERIC_MASK | LC_TIME_MASK | LC_COLLATE_MASK | LC_MONETARY_MASK)
static inline locale_t
newlocale(int mask, const char *name, locale_t base) {
    (void)base;
    int cat = LC_ALL;
    if (mask != LC_ALL_MASK) {
        for (int c = LC_MIN; c <= LC_MAX; c++) {
            if (mask == (1 << c)) cat = c;
        }
    }
    locale_t ans = _create_locale(cat, name);
    if (!ans) errno = ENOENT;
    return ans;
}
static inline void
freelocale(locale_t l) {
    _free_locale(l);
}
static inline double
strtod_l(const char *s, char **end, locale_t l) {
    return _strtod_l(s, end, l);
}
// }}}

#ifdef __cplusplus
}
#endif
