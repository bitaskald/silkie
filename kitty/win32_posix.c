/*
 * win32_posix.c
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * The Win32 implementation of the POSIX layer declared in
 * kitty/win32/posix/. See _kitty_posix.h for its conventions.
 */

#ifdef _WIN32
// The real Winsock headers, see sys/socket.h
#define KITTY_POSIX_REAL_WINSOCK 1

#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <pthread.h>
#include <poll.h>
#include <dlfcn.h>
#include <dirent.h>
#include <fnmatch.h>
#include <signal.h>
#include <sched.h>
#include <unistd.h>
#include "win32/process.h"
#include <tlhelp32.h>
#include <psapi.h>
#include <pwd.h>
#include <bcrypt.h>
#include <ctype.h>
#include <wctype.h>
#include <stdatomic.h>


// Errors {{{
void
kitty_win32_set_errno(DWORD err) {
    switch (err) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_DRIVE:
        case ERROR_BAD_NETPATH:
        case ERROR_BAD_NET_NAME:
        case ERROR_BAD_PATHNAME:
        case ERROR_MOD_NOT_FOUND: errno = ENOENT; break;
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
        case ERROR_WRITE_PROTECT:
        case ERROR_PRIVILEGE_NOT_HELD: errno = EACCES; break;
        case ERROR_FILE_EXISTS:
        case ERROR_ALREADY_EXISTS: errno = EEXIST; break;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
        case ERROR_COMMITMENT_LIMIT: errno = ENOMEM; break;
        case ERROR_INVALID_HANDLE: errno = EBADF; break;
        case ERROR_DIRECTORY: errno = ENOTDIR; break;
        case ERROR_DIR_NOT_EMPTY: errno = ENOTEMPTY; break;
        case ERROR_BROKEN_PIPE:
        case ERROR_NO_DATA:
        case ERROR_PIPE_NOT_CONNECTED: errno = EPIPE; break;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL: errno = ENOSPC; break;
        case ERROR_NOT_SUPPORTED:
        case ERROR_CALL_NOT_IMPLEMENTED: errno = ENOSYS; break;
        case ERROR_FILENAME_EXCED_RANGE: errno = ENAMETOOLONG; break;
        case ERROR_NOT_SAME_DEVICE: errno = EXDEV; break;
        case ERROR_TOO_MANY_OPEN_FILES: errno = EMFILE; break;
        case ERROR_INVALID_FUNCTION: errno = ENOTTY; break;
        case ERROR_NOT_A_REPARSE_POINT: errno = EINVAL; break;
        case ERROR_WAIT_NO_CHILDREN: errno = ECHILD; break;
        case ERROR_OPERATION_ABORTED: errno = EINTR; break;
        default: errno = EINVAL; break;
    }
}

void
kitty_set_errno_from_wsa(void) {
    switch (WSAGetLastError()) {
        case WSAEWOULDBLOCK: errno = EAGAIN; break;
        case WSAEINTR: errno = EINTR; break;
        case WSAEBADF: errno = EBADF; break;
        case WSAENOTSOCK: errno = ENOTSOCK; break;
        case WSAEINVAL: errno = EINVAL; break;
        case WSAEFAULT: errno = EFAULT; break;
        case WSAEMFILE: errno = EMFILE; break;
        case WSAEINPROGRESS: errno = EINPROGRESS; break;
        case WSAEALREADY: errno = EALREADY; break;
        case WSAEISCONN: errno = EISCONN; break;
        case WSAENOTCONN: errno = ENOTCONN; break;
        case WSAECONNRESET: errno = ECONNRESET; break;
        case WSAECONNREFUSED: errno = ECONNREFUSED; break;
        case WSAECONNABORTED: errno = ECONNABORTED; break;
        case WSAETIMEDOUT: errno = ETIMEDOUT; break;
        case WSAEADDRINUSE: errno = EADDRINUSE; break;
        case WSAEADDRNOTAVAIL: errno = EADDRNOTAVAIL; break;
        case WSAENETDOWN: errno = ENETDOWN; break;
        case WSAENETUNREACH: errno = ENETUNREACH; break;
        case WSAEHOSTUNREACH: errno = EHOSTUNREACH; break;
        case WSAENOBUFS: errno = ENOBUFS; break;
        case WSAEACCES: errno = EACCES; break;
        case WSAEAFNOSUPPORT: errno = EAFNOSUPPORT; break;
        case WSAEPROTONOSUPPORT: errno = EPROTONOSUPPORT; break;
        case WSAEOPNOTSUPP: errno = EOPNOTSUPP; break;
        case WSAEMSGSIZE: errno = EMSGSIZE; break;
        case WSAESHUTDOWN: errno = EPIPE; break;
        case WSANOTINITIALISED: errno = ENETDOWN; break;
        default: errno = EIO; break;
    }
}
// }}}

// UTF-8 and UTF-16 {{{
wchar_t *
kitty_win32_utf8_to_wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0) {
        errno = EILSEQ;
        return NULL;
    }
    wchar_t *ans = malloc(sizeof(wchar_t) * (size_t)n);
    if (!ans) {
        errno = ENOMEM;
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, ans, n);
    return ans;
}

char *
kitty_win32_wide_to_utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) {
        errno = EILSEQ;
        return NULL;
    }
    char *ans = malloc((size_t)n);
    if (!ans) {
        errno = ENOMEM;
        return NULL;
    }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, ans, n, NULL, NULL);
    return ans;
}

#define RAII_WIDE(name, src)                                                    \
    wchar_t *name __attribute__((cleanup(free_wide))) = kitty_win32_utf8_to_wide(src); \
    if (!name) return -1;

static void
free_wide(wchar_t **x) {
    free(*x);
    *x = NULL;
}
// }}}

// Files {{{
static void
timespec_from_filetime(const FILETIME *ft, struct timespec *ts) {
    // 100ns intervals since 1601-01-01
    uint64_t t = ((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    const uint64_t epoch_offset = 116444736000000000ull;
    if (t < epoch_offset) {
        ts->tv_sec = 0;
        ts->tv_nsec = 0;
        return;
    }
    t -= epoch_offset;
    ts->tv_sec = (time_t)(t / 10000000ull);
    ts->tv_nsec = (long)((t % 10000000ull) * 100);
}

static int
fill_stat_from_handle(HANDLE h, struct stat *st) {
    memset(st, 0, sizeof(*st));
    DWORD type = GetFileType(h);
    if (type != FILE_TYPE_DISK) {
        if (type == FILE_TYPE_UNKNOWN && GetLastError() != NO_ERROR) {
            kitty_win32_set_errno(GetLastError());
            return -1;
        }
        st->st_mode = type == FILE_TYPE_CHAR ? S_IFCHR : S_IFIFO;
        st->st_mode |= 0600;
        st->st_nlink = 1;
        return 0;
    }
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info)) {
        kitty_win32_set_errno(GetLastError());
        return -1;
    }
    st->st_dev = info.dwVolumeSerialNumber;
    st->st_ino = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    st->st_nlink = info.nNumberOfLinks;
    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) st->st_mode = S_IFDIR | 0700;
    else st->st_mode = S_IFREG | ((info.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0400 : 0600);
    st->st_size = (off_t)(((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow);
    st->st_blksize = 4096;
    st->st_blocks = (st->st_size + 511) / 512;
    timespec_from_filetime(&info.ftLastAccessTime, &st->st_atim);
    timespec_from_filetime(&info.ftLastWriteTime, &st->st_mtim);
    // Windows has no inode change time; the last write is the closest
    timespec_from_filetime(&info.ftLastWriteTime, &st->st_ctim);
    return 0;
}

int
fstat(int fd, struct stat *st) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    return fill_stat_from_handle(h, st);
}

int
stat(const char *path, struct stat *st) {
    RAII_WIDE(w, path);
    HANDLE h = CreateFileW(
        w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        kitty_win32_set_errno(GetLastError());
        return -1;
    }
    int ret = fill_stat_from_handle(h, st);
    CloseHandle(h);
    return ret;
}

int
kitty_posix_open(const char *path, int flags, int mode) {
    RAII_WIDE(w, path);
    DWORD access = 0;
    switch (flags & O_ACCMODE) {
        case O_RDONLY: access = GENERIC_READ; break;
        case O_WRONLY: access = GENERIC_WRITE; break;
        default: access = GENERIC_READ | GENERIC_WRITE; break;
    }
    DWORD disposition;
    if ((flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL)) disposition = CREATE_NEW;
    else if ((flags & (O_CREAT | O_TRUNC)) == (O_CREAT | O_TRUNC)) disposition = CREATE_ALWAYS;
    else if (flags & O_CREAT) disposition = OPEN_ALWAYS;
    else if (flags & O_TRUNC) disposition = TRUNCATE_EXISTING;
    else disposition = OPEN_EXISTING;
    DWORD attrs = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_BACKUP_SEMANTICS;
    if ((flags & O_CREAT) && !(mode & S_IWUSR)) attrs |= FILE_ATTRIBUTE_READONLY;
    // Handles are never inherited: children get only what they are given
    // explicitly, see win32_conpty.c. O_CLOEXEC is therefore always in effect.
    HANDLE h = CreateFileW(w, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition, attrs, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        kitty_win32_set_errno(GetLastError());
        return -1;
    }
    int crt_flags = _O_BINARY | _O_NOINHERIT;
    if (flags & O_APPEND) crt_flags |= _O_APPEND;
    if ((flags & O_ACCMODE) == O_RDONLY) crt_flags |= _O_RDONLY;
    int fd = _open_osfhandle((intptr_t)h, crt_flags);
    if (fd < 0) {
        CloseHandle(h);
        errno = EMFILE;
    }
    return fd;
}

FILE *
kitty_fopen(const char *path, const char *mode) {
    wchar_t *w = kitty_win32_utf8_to_wide(path);
    if (!w) return NULL;
    // POSIX streams are binary. glibc's 'e' (close on exec) is the CRT's 'N'.
    size_t n = strlen(mode);
    wchar_t *wmode = malloc(sizeof(wchar_t) * (n + 2));
    if (!wmode) {
        free(w);
        errno = ENOMEM;
        return NULL;
    }
    size_t j = 0;
    bool has_bt = false;
    for (size_t i = 0; i < n; i++) {
        char c = mode[i];
        if (c == 'b' || c == 't') has_bt = true;
        wmode[j++] = c == 'e' ? L'N' : (wchar_t)c;
    }
    if (!has_bt) wmode[j++] = L'b';
    wmode[j] = 0;
    FILE *ans = _wfopen(w, wmode);
    free(w);
    free(wmode);
    return ans;
}

int
unlink(const char *path) {
    RAII_WIDE(w, path);
    // POSIX semantics: the name goes away at once even if the file is still
    // open, which is what unlink() of an open file does on POSIX.
    HANDLE h = CreateFileW(
        w, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        FILE_DISPOSITION_INFO_EX info = {.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS |
                                                  FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
        BOOL ok = SetFileInformationByHandle(h, FileDispositionInfoEx, &info, sizeof(info));
        DWORD err = GetLastError();
        CloseHandle(h);
        if (ok) return 0;
        if (err != ERROR_INVALID_PARAMETER && err != ERROR_NOT_SUPPORTED) {
            kitty_win32_set_errno(err);
            return -1;
        }
    }
    if (DeleteFileW(w)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
rmdir(const char *path) {
    RAII_WIDE(w, path);
    if (RemoveDirectoryW(w)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
chdir(const char *path) {
    RAII_WIDE(w, path);
    if (SetCurrentDirectoryW(w)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

char *
getcwd(char *buf, size_t sz) {
    DWORD n = GetCurrentDirectoryW(0, NULL);
    if (!n) {
        kitty_win32_set_errno(GetLastError());
        return NULL;
    }
    wchar_t *w = malloc(sizeof(wchar_t) * n);
    if (!w) {
        errno = ENOMEM;
        return NULL;
    }
    if (!GetCurrentDirectoryW(n, w)) {
        kitty_win32_set_errno(GetLastError());
        free(w);
        return NULL;
    }
    char *u = kitty_win32_wide_to_utf8(w);
    free(w);
    if (!u) return NULL;
    if (!buf) return u;  // glibc's extension: allocate when no buffer is given
    size_t len = strlen(u);
    if (len + 1 > sz) {
        free(u);
        errno = ERANGE;
        return NULL;
    }
    memcpy(buf, u, len + 1);
    free(u);
    return buf;
}

int
access(const char *path, int mode) {
    RAII_WIDE(w, path);
    return _waccess(w, mode & (R_OK | W_OK));
}

int
mkdir_posix(const char *path, mode_t mode) {
    (void)mode;
    RAII_WIDE(w, path);
    if (CreateDirectoryW(w, NULL)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
mkdirat(int dirfd, const char *path, mode_t mode) {
    if (dirfd != AT_FDCWD) {
        errno = ENOSYS;
        return -1;
    }
    return mkdir_posix(path, mode);
}

int
rename_posix(const char *src, const char *dest) {
    RAII_WIDE(ws, src);
    RAII_WIDE(wd, dest);
    if (MoveFileExW(ws, wd, MOVEFILE_REPLACE_EXISTING)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
ftruncate(int fd, off_t length) {
    errno_t e = _chsize_s(fd, length);
    if (e) {
        errno = e;
        return -1;
    }
    return 0;
}

// pread()/pwrite() must not move the file offset. ReadFile() with an offset in
// an OVERLAPPED does move it for a synchronous handle, so it is put back.
static ssize_t
positional_io(int fd, void *buf, size_t n, off_t offset, bool is_write) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    if (offset < 0) {
        errno = EINVAL;
        return -1;
    }
    LARGE_INTEGER zero = {0}, saved;
    if (!SetFilePointerEx(h, zero, &saved, FILE_CURRENT)) {
        kitty_win32_set_errno(GetLastError());
        return -1;
    }
    OVERLAPPED o = {.Offset = (DWORD)((uint64_t)offset & 0xffffffff), .OffsetHigh = (DWORD)((uint64_t)offset >> 32)};
    DWORD done = 0, count = n > MAXDWORD ? MAXDWORD : (DWORD)n;
    BOOL ok = is_write ? WriteFile(h, buf, count, &done, &o) : ReadFile(h, buf, count, &done, &o);
    DWORD err = GetLastError();
    SetFilePointerEx(h, saved, NULL, FILE_BEGIN);
    if (!ok) {
        if (!is_write && err == ERROR_HANDLE_EOF) return 0;
        kitty_win32_set_errno(err);
        return -1;
    }
    return (ssize_t)done;
}

ssize_t
pread(int fd, void *buf, size_t n, off_t offset) {
    return positional_io(fd, buf, n, offset, false);
}

ssize_t
pwrite(int fd, const void *buf, size_t n, off_t offset) {
    return positional_io(fd, (void *)buf, n, offset, true);
}

int
lockf(int fd, int function, off_t size) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    LARGE_INTEGER zero = {0}, pos;
    if (!SetFilePointerEx(h, zero, &pos, FILE_CURRENT)) {
        kitty_win32_set_errno(GetLastError());
        return -1;
    }
    // A size of zero locks from the offset to the end of the file however far
    // it grows: lock everything up to the largest possible offset.
    uint64_t start = (uint64_t)pos.QuadPart, len = size > 0 ? (uint64_t)size : UINT64_MAX - start;
    if (size < 0) {
        if ((uint64_t)(-size) > start) {
            errno = EINVAL;
            return -1;
        }
        start -= (uint64_t)(-size);
        len = (uint64_t)(-size);
    }
    OVERLAPPED o = {.Offset = (DWORD)(start & 0xffffffff), .OffsetHigh = (DWORD)(start >> 32)};
    DWORD lo = (DWORD)(len & 0xffffffff), hi = (DWORD)(len >> 32);
    BOOL ok;
    switch (function) {
        case F_ULOCK: ok = UnlockFileEx(h, 0, lo, hi, &o); break;
        case F_LOCK: ok = LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK, 0, lo, hi, &o); break;
        case F_TLOCK: ok = LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, lo, hi, &o); break;
        case F_TEST:
            ok = LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, lo, hi, &o);
            if (ok) UnlockFileEx(h, 0, lo, hi, &o);
            break;
        default: errno = EINVAL; return -1;
    }
    if (ok) return 0;
    DWORD err = GetLastError();
    if (err == ERROR_LOCK_VIOLATION || err == ERROR_IO_PENDING) errno = EAGAIN;
    else kitty_win32_set_errno(err);
    return -1;
}

static bool
fill_random(void *buf, size_t n) {
    return BCRYPT_SUCCESS(BCryptGenRandom(NULL, buf, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

int
mkostemp(char *template_, int flags) {
    static const char chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    size_t len = strlen(template_), num_x = 0;
    while (num_x < len && template_[len - 1 - num_x] == 'X') num_x++;
    if (num_x < 6) {
        errno = EINVAL;
        return -1;
    }
    char *x = template_ + len - num_x;
    while (true) {
        unsigned char r[64];
        for (size_t i = 0; i < num_x; i++) {
            if (i % sizeof(r) == 0 && !fill_random(r, sizeof(r))) {
                errno = EIO;
                return -1;
            }
            x[i] = chars[r[i % sizeof(r)] % (sizeof(chars) - 1)];
        }
        int fd = kitty_posix_open(template_, O_RDWR | O_CREAT | O_EXCL | (flags & O_APPEND), 0600);
        if (fd > -1 || errno != EEXIST) return fd;
    }
}

int
mkstemp(char *template_) {
    return mkostemp(template_, 0);
}

static char *
strip_extended_prefix(char *p) {
    // GetFinalPathNameByHandleW() returns \\?\C:\... or \\?\UNC\server\share
    if (strncmp(p, "\\\\?\\UNC\\", 8) == 0) {
        memmove(p + 2, p + 8, strlen(p + 8) + 1);
    } else if (strncmp(p, "\\\\?\\", 4) == 0) {
        memmove(p, p + 4, strlen(p + 4) + 1);
    }
    return p;
}

char *
realpath(const char *path, char *resolved) {
    wchar_t *w = kitty_win32_utf8_to_wide(path);
    if (!w) return NULL;
    HANDLE h = CreateFileW(
        w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        kitty_win32_set_errno(GetLastError());
        return NULL;
    }
    DWORD n = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    wchar_t *out = n ? malloc(sizeof(wchar_t) * (n + 1)) : NULL;
    if (!out || !GetFinalPathNameByHandleW(h, out, n + 1, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS)) {
        if (out) kitty_win32_set_errno(GetLastError());
        else if (n) errno = ENOMEM;
        else kitty_win32_set_errno(GetLastError());
        free(out);
        CloseHandle(h);
        return NULL;
    }
    CloseHandle(h);
    char *u = kitty_win32_wide_to_utf8(out);
    free(out);
    if (!u) return NULL;
    strip_extended_prefix(u);
    if (!resolved) return u;
    size_t len = strlen(u);
    if (len >= PATH_MAX) {  // the caller's buffer is PATH_MAX bytes, as POSIX specifies
        free(u);
        errno = ENAMETOOLONG;
        return NULL;
    }
    memcpy(resolved, u, len + 1);
    free(u);
    return resolved;
}

#ifndef FSCTL_GET_REPARSE_POINT
// CTL_CODE(FILE_DEVICE_FILE_SYSTEM, 42, METHOD_BUFFERED, FILE_ANY_ACCESS), from winioctl.h
#define FSCTL_GET_REPARSE_POINT 0x000900A8
#endif

// The reparse data structure is in the DDK's ntifs.h, not in the SDK
typedef struct {
    ULONG ReparseTag;
    USHORT ReparseDataLength;
    USHORT Reserved;
    union {
        struct {
            USHORT SubstituteNameOffset, SubstituteNameLength, PrintNameOffset, PrintNameLength;
            ULONG Flags;
            WCHAR PathBuffer[1];
        } SymbolicLinkReparseBuffer;
        struct {
            USHORT SubstituteNameOffset, SubstituteNameLength, PrintNameOffset, PrintNameLength;
            WCHAR PathBuffer[1];
        } MountPointReparseBuffer;
    };
} KittyReparseData;

ssize_t
readlink(const char *path, char *buf, size_t sz) {
    RAII_WIDE(w, path);
    HANDLE h = CreateFileW(
        w, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        kitty_win32_set_errno(GetLastError());
        return -1;
    }
    size_t cap = 1024;
    KittyReparseData *data = NULL;
    DWORD got = 0;
    while (true) {
        free(data);
        data = malloc(cap);
        if (!data) {
            CloseHandle(h);
            errno = ENOMEM;
            return -1;
        }
        if (DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, NULL, 0, data, (DWORD)cap, &got, NULL)) break;
        DWORD err = GetLastError();
        if (err == ERROR_MORE_DATA || err == ERROR_INSUFFICIENT_BUFFER) {
            if (cap > SIZE_MAX / 2) {
                errno = ENOMEM;
                free(data);
                CloseHandle(h);
                return -1;
            }
            cap *= 2;
            continue;
        }
        free(data);
        CloseHandle(h);
        kitty_win32_set_errno(err);  // a file that is not a link gives ERROR_NOT_A_REPARSE_POINT: EINVAL, as POSIX
        return -1;
    }
    CloseHandle(h);
    const WCHAR *name;
    size_t name_len;
    if (data->ReparseTag == IO_REPARSE_TAG_SYMLINK) {
        name = data->SymbolicLinkReparseBuffer.PathBuffer + data->SymbolicLinkReparseBuffer.PrintNameOffset / sizeof(WCHAR);
        name_len = data->SymbolicLinkReparseBuffer.PrintNameLength / sizeof(WCHAR);
    } else if (data->ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) {
        name = data->MountPointReparseBuffer.PathBuffer + data->MountPointReparseBuffer.PrintNameOffset / sizeof(WCHAR);
        name_len = data->MountPointReparseBuffer.PrintNameLength / sizeof(WCHAR);
    } else {
        free(data);
        errno = EINVAL;
        return -1;
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, name, (int)name_len, NULL, 0, NULL, NULL);
    char *u = malloc((size_t)n + 1);
    if (!u) {
        free(data);
        errno = ENOMEM;
        return -1;
    }
    WideCharToMultiByte(CP_UTF8, 0, name, (int)name_len, u, n, NULL, NULL);
    free(data);
    // readlink() truncates to the buffer and does not terminate, as POSIX says
    size_t copy = (size_t)n < sz ? (size_t)n : sz;
    memcpy(buf, u, copy);
    free(u);
    return (ssize_t)copy;
}

int
fcntl(int fd, int cmd, ...) {
    va_list ap;
    va_start(ap, cmd);
    long arg = va_arg(ap, long);
    va_end(ap);
    bool is_sock = kitty_is_socket(fd);
    HANDLE h = is_sock ? (HANDLE)(intptr_t)fd : (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    switch (cmd) {
        case F_GETFD: {
            DWORD flags;
            if (!GetHandleInformation(h, &flags)) {
                kitty_win32_set_errno(GetLastError());
                return -1;
            }
            return (flags & HANDLE_FLAG_INHERIT) ? 0 : FD_CLOEXEC;
        }
        case F_SETFD:
            if (!SetHandleInformation(h, HANDLE_FLAG_INHERIT, (arg & FD_CLOEXEC) ? 0 : HANDLE_FLAG_INHERIT)) {
                kitty_win32_set_errno(GetLastError());
                return -1;
            }
            return 0;
        case F_GETFL: {
            extern bool kitty_socket_is_nonblocking(int fd);
            return O_RDWR | ((is_sock && kitty_socket_is_nonblocking(fd)) ? O_NONBLOCK : 0);
        }
        case F_SETFL:
            if (is_sock) {
                extern int kitty_socket_set_nonblocking(int fd, bool on);
                return kitty_socket_set_nonblocking(fd, (arg & O_NONBLOCK) != 0);
            }
            // Only sockets can be non-blocking on Windows
            if (arg & O_NONBLOCK) {
                errno = ENOTSUP;
                return -1;
            }
            return 0;
        default: errno = EINVAL; return -1;
    }
}
// }}}

// Sockets {{{
static INIT_ONCE wsa_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK
do_wsa_startup(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

static bool
ensure_wsa(void) {
    if (InitOnceExecuteOnce(&wsa_once, do_wsa_startup, NULL, NULL)) return true;
    errno = ENETDOWN;
    return false;
}

#define SOCK(fd) ((SOCKET)(intptr_t)(fd))

// The sockets Silkie created, with whether each is non-blocking: Winsock has no
// way to ask. An open addressing hash table that grows with the number of
// sockets.
typedef struct {
    int fd;  // -1 for an empty slot, -2 for a removed one
    bool nonblocking;
} SocketEntry;
static SRWLOCK sockets_lock = SRWLOCK_INIT;
static SocketEntry *sockets = NULL;
static size_t sockets_capacity = 0, sockets_count = 0, sockets_used = 0;

static size_t
socket_hash(int fd, size_t cap) {
    uint64_t h = (uint64_t)(uint32_t)fd * 0x9E3779B97F4A7C15ull;
    return (size_t)(h >> 32) & (cap - 1);
}

static SocketEntry *
find_socket_entry(int fd) {
    if (!sockets_capacity) return NULL;
    for (size_t i = socket_hash(fd, sockets_capacity), n = 0; n < sockets_capacity; i = (i + 1) & (sockets_capacity - 1), n++) {
        if (sockets[i].fd == fd) return sockets + i;
        if (sockets[i].fd == -1) return NULL;
    }
    return NULL;
}

static bool
rehash_sockets(size_t new_cap) {
    SocketEntry *n = malloc(new_cap * sizeof(SocketEntry));
    if (!n) return false;
    for (size_t i = 0; i < new_cap; i++) n[i].fd = -1;
    for (size_t i = 0; i < sockets_capacity; i++) {
        if (sockets[i].fd < 0) continue;
        size_t j = socket_hash(sockets[i].fd, new_cap);
        while (n[j].fd != -1) j = (j + 1) & (new_cap - 1);
        n[j] = sockets[i];
    }
    free(sockets);
    sockets = n;
    sockets_capacity = new_cap;
    sockets_used = sockets_count;
    return true;
}

static bool
add_socket(int fd) {
    bool ok = true;
    AcquireSRWLockExclusive(&sockets_lock);
    if ((sockets_used + 1) * 2 > sockets_capacity) {
        size_t cap = sockets_capacity ? sockets_capacity : 64;
        while ((sockets_count + 1) * 2 > cap) {
            if (cap > SIZE_MAX / 2 / sizeof(SocketEntry)) {
                ok = false;
                break;
            }
            cap *= 2;
        }
        if (ok) ok = rehash_sockets(cap);
    }
    if (ok) {
        size_t i = socket_hash(fd, sockets_capacity);
        while (sockets[i].fd >= 0 && sockets[i].fd != fd) i = (i + 1) & (sockets_capacity - 1);
        if (sockets[i].fd != fd) {
            if (sockets[i].fd == -1) sockets_used++;
            sockets_count++;
        }
        sockets[i].fd = fd;
        sockets[i].nonblocking = false;
    }
    ReleaseSRWLockExclusive(&sockets_lock);
    if (!ok) errno = ENOMEM;
    return ok;
}

static void
remove_socket(int fd) {
    AcquireSRWLockExclusive(&sockets_lock);
    SocketEntry *e = find_socket_entry(fd);
    if (e) {
        e->fd = -2;
        sockets_count--;
    }
    ReleaseSRWLockExclusive(&sockets_lock);
}

bool
kitty_is_socket(int fd) {
    if (fd < 0) return false;
    AcquireSRWLockShared(&sockets_lock);
    bool ans = find_socket_entry(fd) != NULL;
    ReleaseSRWLockShared(&sockets_lock);
    return ans;
}

bool
kitty_socket_is_nonblocking(int fd) {
    AcquireSRWLockShared(&sockets_lock);
    SocketEntry *e = find_socket_entry(fd);
    bool ans = e && e->nonblocking;
    ReleaseSRWLockShared(&sockets_lock);
    return ans;
}

int
kitty_socket_set_nonblocking(int fd, bool on) {
    u_long mode = on ? 1 : 0;
    if (ioctlsocket(SOCK(fd), FIONBIO, &mode) != 0) {
        kitty_set_errno_from_wsa();
        return -1;
    }
    AcquireSRWLockExclusive(&sockets_lock);
    SocketEntry *e = find_socket_entry(fd);
    if (e) e->nonblocking = on;
    ReleaseSRWLockExclusive(&sockets_lock);
    return 0;
}

static int
wrap_socket(SOCKET s, bool nonblocking) {
    // Kernel handles have only their low 32 bits significant, see _kitty_posix.h
    if ((uintptr_t)s > (uintptr_t)INT_MAX) {
        closesocket(s);
        errno = EMFILE;
        return -1;
    }
    int fd = (int)(intptr_t)s;
    if (!add_socket(fd)) {
        closesocket(s);
        return -1;
    }
    if (nonblocking && kitty_socket_set_nonblocking(fd, true) != 0) {
        int e = errno;
        sock_close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

int
kitty_socket(int domain, int type, int protocol) {
    if (!ensure_wsa()) return -1;
    bool nonblocking = (type & SOCK_NONBLOCK) != 0;
    type &= ~SOCK_NONBLOCK;
    // Overlapped, as socket() makes them: on a handle opened for synchronous I/O
    // Windows runs one call at a time, so a send() would wait for a recv()
    // blocked in another thread to finish
    SOCKET s = WSASocketW(domain, type, protocol, NULL, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) {
        kitty_set_errno_from_wsa();
        return -1;
    }
    return wrap_socket(s, nonblocking);
}

int
kitty_accept(int fd, struct sockaddr *addr, socklen_t *len) {
    SOCKET s = accept(SOCK(fd), addr, len);
    if (s == INVALID_SOCKET) {
        kitty_set_errno_from_wsa();
        return -1;
    }
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
    return wrap_socket(s, false);
}

#define WSA_CALL(expr)              \
    if ((expr) == SOCKET_ERROR) {   \
        kitty_set_errno_from_wsa(); \
        return -1;                  \
    }                               \
    return 0;

int
kitty_bind(int fd, const struct sockaddr *addr, socklen_t len) {
    WSA_CALL(bind(SOCK(fd), addr, len));
}

int
kitty_listen(int fd, int backlog) {
    WSA_CALL(listen(SOCK(fd), backlog));
}

int
kitty_connect(int fd, const struct sockaddr *addr, socklen_t len) {
    WSA_CALL(connect(SOCK(fd), addr, len));
}

int
kitty_shutdown(int fd, int how) {
    WSA_CALL(shutdown(SOCK(fd), how));
}

int
kitty_getsockopt(int fd, int level, int name, void *val, socklen_t *len) {
    WSA_CALL(getsockopt(SOCK(fd), level, name, val, len));
}

int
kitty_setsockopt(int fd, int level, int name, const void *val, socklen_t len) {
    WSA_CALL(setsockopt(SOCK(fd), level, name, val, len));
}

int
kitty_getsockname(int fd, struct sockaddr *addr, socklen_t *len) {
    WSA_CALL(getsockname(SOCK(fd), addr, len));
}
#undef WSA_CALL

ssize_t
kitty_send(int fd, const void *buf, size_t n, int flags) {
    int ret = send(SOCK(fd), buf, n > INT_MAX ? INT_MAX : (int)n, flags);
    if (ret == SOCKET_ERROR) {
        kitty_set_errno_from_wsa();
        return -1;
    }
    return ret;
}

ssize_t
kitty_recv(int fd, void *buf, size_t n, int flags) {
    int ret = recv(SOCK(fd), buf, n > INT_MAX ? INT_MAX : (int)n, flags);
    if (ret == SOCKET_ERROR) {
        // A connection the peer closed abruptly reads as end of file, as a POSIX pipe does
        if (WSAGetLastError() == WSAECONNRESET || WSAGetLastError() == WSAESHUTDOWN) return 0;
        kitty_set_errno_from_wsa();
        return -1;
    }
    return ret;
}

ssize_t
sock_read(int fd, void *buf, size_t n) {
    return kitty_recv(fd, buf, n, 0);
}

ssize_t
sock_write(int fd, const void *buf, size_t n) {
    ssize_t ret = kitty_send(fd, buf, n, 0);
    // Writing to a closed connection is EPIPE on POSIX
    if (ret < 0 && (errno == ECONNRESET || errno == ECONNABORTED || errno == ENOTCONN)) errno = EPIPE;
    return ret;
}

int
sock_close(int fd) {
    kitty_conpty_forget(fd);
    remove_socket(fd);
    if (closesocket(SOCK(fd)) != 0) {
        kitty_set_errno_from_wsa();
        return -1;
    }
    return 0;
}

// A connected pair of stream sockets: AF_UNIX through a listener at a random
// name in the user's temporary directory (whose ACL admits only the user), or
// TCP on the loopback interface if AF_UNIX is unavailable or the path does not
// fit in sun_path. Either way the connection is checked with a random token, so
// a process that connects to the listener first is not taken for the peer.
static void
delete_utf8_path(const char *path) {
    wchar_t *w = kitty_win32_utf8_to_wide(path);
    if (w) DeleteFileW(w);
    free(w);
}

static int
connected_pair(int domain, int fds[2]) {
    int listener = -1, client = -1, server = -1;
    struct sockaddr_storage addr = {0};
    socklen_t addrlen = 0;
    wchar_t wpath[MAX_PATH + 1];  // GetTempPathW() returns at most MAX_PATH+1 characters
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];  // sun_path is a fixed array in the AF_UNIX ABI
    bool have_path = false;
    if (domain == AF_UNIX) {
        DWORD n = GetTempPathW(MAX_PATH + 1, wpath);
        uint64_t rnd[2];
        if (!n || !fill_random(rnd, sizeof(rnd))) return -1;
        char *dir = kitty_win32_wide_to_utf8(wpath);
        if (!dir) return -1;
        int len = snprintf(path, sizeof(path), "%ssilkie-%016llx%016llx.sock", dir, (unsigned long long)rnd[0], (unsigned long long)rnd[1]);
        free(dir);
        if (len < 0 || (size_t)len >= sizeof(path)) domain = AF_INET;
        else {
            struct sockaddr_un *a = (struct sockaddr_un *)&addr;
            a->sun_family = AF_UNIX;
            memcpy(a->sun_path, path, (size_t)len + 1);
            addrlen = sizeof(*a);
            have_path = true;
        }
    }
    if (domain != AF_UNIX) {
        struct sockaddr_in *a = (struct sockaddr_in *)&addr;
        a->sin_family = AF_INET;
        a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a->sin_port = 0;
        addrlen = sizeof(*a);
    }
    if ((listener = kitty_socket(domain, SOCK_STREAM, 0)) < 0) {
        if (domain == AF_UNIX) return connected_pair(AF_INET, fds);
        return -1;
    }
#define FAIL                                \
    {                                       \
        int e_ = errno;                     \
        if (listener > -1) sock_close(listener); \
        if (client > -1) sock_close(client);     \
        if (server > -1) sock_close(server);     \
        if (have_path) delete_utf8_path(path); \
        errno = e_;                         \
        return -1;                          \
    }
    if (kitty_bind(listener, (struct sockaddr *)&addr, addrlen) != 0) FAIL;
    if (domain != AF_UNIX && kitty_getsockname(listener, (struct sockaddr *)&addr, &addrlen) != 0) FAIL;
    if (kitty_listen(listener, 1) != 0) FAIL;
    if ((client = kitty_socket(domain, SOCK_STREAM, 0)) < 0) FAIL;
    if (kitty_connect(client, (struct sockaddr *)&addr, addrlen) != 0) FAIL;
    uint64_t token[2], received[2];
    if (!fill_random(token, sizeof(token))) {
        errno = EIO;
        FAIL;
    }
    if (kitty_send(client, token, sizeof(token), 0) != (ssize_t)sizeof(token)) FAIL;
    while (true) {
        if ((server = kitty_accept(listener, NULL, NULL)) < 0) FAIL;
        size_t got = 0;
        while (got < sizeof(received)) {
            ssize_t n = kitty_recv(server, (char *)received + got, sizeof(received) - got, 0);
            if (n <= 0) break;
            got += (size_t)n;
        }
        if (got == sizeof(received) && memcmp(token, received, sizeof(token)) == 0) break;
        sock_close(server);
        server = -1;
    }
    sock_close(listener);
    listener = -1;
    if (have_path) delete_utf8_path(path);
#undef FAIL
    if (domain == AF_INET) {
        BOOL one = TRUE;
        setsockopt(SOCK(client), IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
        setsockopt(SOCK(server), IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
    }
    fds[0] = server;
    fds[1] = client;
    return 0;
}

int
kitty_socketpair(int domain, int type, int protocol, int fds[2]) {
    (void)protocol;
    bool nonblocking = (type & SOCK_NONBLOCK) != 0;
    if ((type & ~SOCK_NONBLOCK) != SOCK_STREAM || (domain != AF_UNIX && domain != AF_INET)) {
        errno = EOPNOTSUPP;
        return -1;
    }
    if (!ensure_wsa()) return -1;
    if (connected_pair(domain, fds) != 0) return -1;
    if (nonblocking) {
        if (kitty_socket_set_nonblocking(fds[0], true) != 0 || kitty_socket_set_nonblocking(fds[1], true) != 0) {
            int e = errno;
            sock_close(fds[0]);
            sock_close(fds[1]);
            errno = e;
            return -1;
        }
    }
    return 0;
}

int
poll(struct pollfd *fds, nfds_t nfds, int timeout) {
    if (!ensure_wsa()) return -1;
    WSAPOLLFD *w = NULL;
    size_t *map = NULL;
    size_t m = 0;
    if (nfds) {
        // nfds_t is 32 bits, so the sizes cannot overflow a 64 bit size_t
        w = malloc(nfds * sizeof(WSAPOLLFD));
        map = malloc(nfds * sizeof(size_t));
        if (!w || !map) {
            free(w);
            free(map);
            errno = ENOMEM;
            return -1;
        }
    }
    for (nfds_t i = 0; i < nfds; i++) {
        fds[i].revents = 0;
        if (fds[i].fd < 0) continue;  // skipped, as POSIX says
        w[m].fd = SOCK(fds[i].fd);
        // WSAPoll() rejects any event bits but these
        w[m].events = fds[i].events & (POLLRDNORM | POLLRDBAND | POLLWRNORM);
        w[m].revents = 0;
        map[m++] = i;
    }
    int ret;
    if (!m) {
        // Nothing to wait for: poll() with no descriptors sleeps for the timeout
        free(w);
        free(map);
        if (timeout < 0) {
            Sleep(INFINITE);
            return 0;
        }
        Sleep((DWORD)timeout);
        return 0;
    }
    if (m > ULONG_MAX) {
        free(w);
        free(map);
        errno = EINVAL;
        return -1;
    }
    ret = WSAPoll(w, (ULONG)m, timeout);
    if (ret == SOCKET_ERROR) {
        kitty_set_errno_from_wsa();
        free(w);
        free(map);
        return -1;
    }
    for (size_t j = 0; j < m; j++) fds[map[j]].revents = w[j].revents;
    free(w);
    free(map);
    return ret;
}
// }}}

// Time {{{
static int64_t
qpc_frequency(void) {
    static int64_t freq = 0;
    if (!freq) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);  // cannot fail on Windows XP and later
        freq = f.QuadPart;
    }
    return freq;
}

int
clock_gettime(clockid_t clock, struct timespec *ts) {
    switch (clock) {
        case CLOCK_MONOTONIC:
        case CLOCK_MONOTONIC_RAW:
        case CLOCK_BOOTTIME: {
            LARGE_INTEGER c;
            QueryPerformanceCounter(&c);
            int64_t f = qpc_frequency();
            ts->tv_sec = (time_t)(c.QuadPart / f);
            ts->tv_nsec = (long)((c.QuadPart % f) * 1000000000ll / f);
            return 0;
        }
        case CLOCK_REALTIME: {
            FILETIME ft;
            GetSystemTimePreciseAsFileTime(&ft);
            timespec_from_filetime(&ft, ts);
            return 0;
        }
        case CLOCK_PROCESS_CPUTIME_ID:
        case CLOCK_THREAD_CPUTIME_ID: {
            FILETIME c, e, k, u;
            BOOL ok = clock == CLOCK_PROCESS_CPUTIME_ID ? GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)
                                                        : GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u);
            if (!ok) {
                kitty_win32_set_errno(GetLastError());
                return -1;
            }
            uint64_t t = (((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime);
            ts->tv_sec = (time_t)(t / 10000000ull);
            ts->tv_nsec = (long)((t % 10000000ull) * 100);
            return 0;
        }
        default: errno = EINVAL; return -1;
    }
}

int
gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    tv->tv_sec = (long)ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}

int
nanosleep(const struct timespec *req, struct timespec *rem) {
    if (req->tv_nsec < 0 || req->tv_nsec >= 1000000000 || req->tv_sec < 0) {
        errno = EINVAL;
        return -1;
    }
    if (rem) {
        rem->tv_sec = 0;
        rem->tv_nsec = 0;
    }
    // Sleep() has the scheduler's tick resolution (15.6ms by default); a high
    // resolution waitable timer sleeps for the time asked.
    HANDLE t = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    // Relative due times are negative, in 100ns units
    int64_t ticks = (int64_t)req->tv_sec * 10000000ll + (req->tv_nsec + 99) / 100;
    if (t) {
        LARGE_INTEGER due = {.QuadPart = -ticks};
        if (SetWaitableTimer(t, &due, 0, NULL, NULL, FALSE)) {
            WaitForSingleObject(t, INFINITE);
            CloseHandle(t);
            return 0;
        }
        CloseHandle(t);
    }
    int64_t ms = (ticks + 9999) / 10000;
    while (ms > 0) {
        DWORD chunk = ms >= INFINITE ? INFINITE - 1 : (DWORD)ms;
        Sleep(chunk);
        ms -= chunk;
    }
    return 0;
}

int
usleep(useconds_t usec) {
    struct timespec ts = {.tv_sec = usec / 1000000, .tv_nsec = (long)(usec % 1000000) * 1000};
    return nanosleep(&ts, NULL);
}

unsigned int
sleep(unsigned int seconds) {
    struct timespec ts = {.tv_sec = seconds};
    nanosleep(&ts, NULL);
    return 0;
}

int
sched_yield(void) {
    SwitchToThread();
    return 0;
}
// }}}

// Threads {{{
struct kitty_pthread {
    HANDLE handle;
    DWORD id;
    void *(*start)(void *);
    void *arg, *ret;
    LONG refs;
};

static DWORD self_slot = FLS_OUT_OF_INDEXES;
static INIT_ONCE self_slot_once = INIT_ONCE_STATIC_INIT;

static void
release_thread(struct kitty_pthread *t) {
    if (InterlockedDecrement(&t->refs) == 0) {
        if (t->handle) CloseHandle(t->handle);
        free(t);
    }
}

static void NTAPI
self_slot_destructor(void *p) {
    if (p) release_thread(p);
}

static BOOL CALLBACK
init_self_slot(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    self_slot = FlsAlloc(self_slot_destructor);
    return self_slot != FLS_OUT_OF_INDEXES;
}

static bool
ensure_self_slot(void) {
    return InitOnceExecuteOnce(&self_slot_once, init_self_slot, NULL, NULL) != 0;
}

static unsigned __stdcall
thread_trampoline(void *p) {
    struct kitty_pthread *t = p;
    // The slot holds a reference that the slot's destructor drops at thread exit
    FlsSetValue(self_slot, t);
    t->ret = t->start(t->arg);
    return 0;
}

int
pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*start)(void *), void *arg) {
    if (!ensure_self_slot()) return EAGAIN;
    struct kitty_pthread *t = calloc(1, sizeof(*t));
    if (!t) return ENOMEM;
    t->start = start;
    t->arg = arg;
    // One reference for the thread itself, one for the caller's handle unless detached
    bool detached = attr && attr->detachstate == PTHREAD_CREATE_DETACHED;
    t->refs = detached ? 1 : 2;
    unsigned id;
    uintptr_t h = _beginthreadex(NULL, attr ? (unsigned)attr->stacksize : 0, thread_trampoline, t, CREATE_SUSPENDED, &id);
    if (!h) {
        free(t);
        return errno == EINVAL ? EINVAL : EAGAIN;
    }
    t->handle = (HANDLE)h;
    t->id = id;
    if (thread) *thread = t;
    ResumeThread(t->handle);
    if (!thread && !detached) release_thread(t);
    return 0;
}

int
pthread_join(pthread_t t, void **retval) {
    if (!t) return ESRCH;
    if (t->id == GetCurrentThreadId()) return EDEADLK;
    if (WaitForSingleObject(t->handle, INFINITE) != WAIT_OBJECT_0) return EINVAL;
    if (retval) *retval = t->ret;
    release_thread(t);
    return 0;
}

int
pthread_detach(pthread_t t) {
    if (!t) return ESRCH;
    release_thread(t);
    return 0;
}

pthread_t
pthread_self(void) {
    if (!ensure_self_slot()) return NULL;
    struct kitty_pthread *t = FlsGetValue(self_slot);
    if (t) return t;
    // A thread Silkie did not start, such as the main thread
    t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->refs = 1;
    t->id = GetCurrentThreadId();
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &t->handle, 0, FALSE, DUPLICATE_SAME_ACCESS);
    FlsSetValue(self_slot, t);
    return t;
}

int
pthread_equal(pthread_t a, pthread_t b) {
    return a && b && a->id == b->id;
}

int
pthread_setname_np(pthread_t t, const char *name) {
    if (!t) return ESRCH;
    wchar_t *w = kitty_win32_utf8_to_wide(name);
    if (!w) return errno;
    HRESULT hr = SetThreadDescription(t->handle, w);
    free(w);
    return SUCCEEDED(hr) ? 0 : EINVAL;
}

int
pthread_setschedparam(pthread_t t, int policy, const struct sched_param *param) {
    (void)param;
    if (!t) return ESRCH;
    int prio = policy == SCHED_IDLE ? THREAD_PRIORITY_IDLE : THREAD_PRIORITY_NORMAL;
    return SetThreadPriority(t->handle, prio) ? 0 : EPERM;
}

int
setpriority(int which, int who, int prio) {
    if (which != PRIO_PROCESS || who != 0) {
        errno = EINVAL;
        return -1;
    }
    // A nice value applies to the calling thread, as on Linux
    int p = prio >= 19 ? THREAD_PRIORITY_IDLE
            : prio >= 10 ? THREAD_PRIORITY_LOWEST
            : prio > 0   ? THREAD_PRIORITY_BELOW_NORMAL
            : prio == 0  ? THREAD_PRIORITY_NORMAL
            : prio > -10 ? THREAD_PRIORITY_ABOVE_NORMAL
                         : THREAD_PRIORITY_HIGHEST;
    if (SetThreadPriority(GetCurrentThread(), p)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
pthread_attr_init(pthread_attr_t *attr) {
    attr->detachstate = PTHREAD_CREATE_JOINABLE;
    attr->stacksize = 0;
    return 0;
}

int
pthread_attr_destroy(pthread_attr_t *attr) {
    (void)attr;
    return 0;
}

int
pthread_attr_setdetachstate(pthread_attr_t *attr, int state) {
    attr->detachstate = state;
    return 0;
}

int
pthread_attr_setstacksize(pthread_attr_t *attr, size_t size) {
    if (size > UINT_MAX) return EINVAL;
    attr->stacksize = size;
    return 0;
}

_Static_assert(sizeof(pthread_mutex_t) == sizeof(SRWLOCK), "pthread_mutex_t must hold an SRWLOCK");
_Static_assert(sizeof(pthread_cond_t) == sizeof(CONDITION_VARIABLE), "pthread_cond_t must hold a CONDITION_VARIABLE");
_Static_assert(sizeof(pthread_once_t) == sizeof(INIT_ONCE), "pthread_once_t must hold an INIT_ONCE");

int
pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr) {
    (void)attr;
    InitializeSRWLock((PSRWLOCK)m);
    return 0;
}

int
pthread_mutex_destroy(pthread_mutex_t *m) {
    (void)m;
    return 0;
}

int
pthread_mutex_lock(pthread_mutex_t *m) {
    AcquireSRWLockExclusive((PSRWLOCK)m);
    return 0;
}

int
pthread_mutex_trylock(pthread_mutex_t *m) {
    return TryAcquireSRWLockExclusive((PSRWLOCK)m) ? 0 : EBUSY;
}

int
pthread_mutex_unlock(pthread_mutex_t *m) {
    ReleaseSRWLockExclusive((PSRWLOCK)m);
    return 0;
}

int
pthread_mutexattr_init(pthread_mutexattr_t *a) {
    a->type = PTHREAD_MUTEX_DEFAULT;
    return 0;
}

int
pthread_mutexattr_destroy(pthread_mutexattr_t *a) {
    (void)a;
    return 0;
}

int
pthread_mutexattr_settype(pthread_mutexattr_t *a, int type) {
    // Slim reader/writer locks cannot be recursive
    if (type != PTHREAD_MUTEX_NORMAL) return EINVAL;
    a->type = type;
    return 0;
}

int
pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr) {
    (void)attr;
    InitializeConditionVariable((PCONDITION_VARIABLE)c);
    return 0;
}

int
pthread_cond_destroy(pthread_cond_t *c) {
    (void)c;
    return 0;
}

int
pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    return SleepConditionVariableSRW((PCONDITION_VARIABLE)c, (PSRWLOCK)m, INFINITE, 0) ? 0 : EINVAL;
}

int
pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abstime) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t ms = ((int64_t)abstime->tv_sec - (int64_t)now.tv_sec) * 1000 + (abstime->tv_nsec - now.tv_nsec) / 1000000;
    if (ms < 0) ms = 0;
    if (ms >= INFINITE) ms = INFINITE - 1;
    if (SleepConditionVariableSRW((PCONDITION_VARIABLE)c, (PSRWLOCK)m, (DWORD)ms, 0)) return 0;
    return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
}

int
pthread_cond_signal(pthread_cond_t *c) {
    WakeConditionVariable((PCONDITION_VARIABLE)c);
    return 0;
}

int
pthread_cond_broadcast(pthread_cond_t *c) {
    WakeAllConditionVariable((PCONDITION_VARIABLE)c);
    return 0;
}

static BOOL CALLBACK
run_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)ctx;
    void (*fn)(void) = (void (*)(void))param;
    fn();
    return TRUE;
}

int
pthread_once(pthread_once_t *once, void (*fn)(void)) {
    return InitOnceExecuteOnce((PINIT_ONCE)once, run_once, (PVOID)fn, NULL) ? 0 : EINVAL;
}

int
pthread_key_create(pthread_key_t *key, void (*destructor)(void *)) {
    // Fiber local storage runs the destructor at thread exit, like a pthread key
    DWORD k = FlsAlloc((PFLS_CALLBACK_FUNCTION)destructor);
    if (k == FLS_OUT_OF_INDEXES) return EAGAIN;
    *key = k;
    return 0;
}

int
pthread_key_delete(pthread_key_t key) {
    return FlsFree((DWORD)key) ? 0 : EINVAL;
}

void *
pthread_getspecific(pthread_key_t key) {
    return FlsGetValue((DWORD)key);
}

int
pthread_setspecific(pthread_key_t key, const void *value) {
    return FlsSetValue((DWORD)key, (PVOID)value) ? 0 : EINVAL;
}
// }}}

// Dynamic loading {{{
static _Thread_local char *dl_error = NULL;

static void
set_dl_error(DWORD err, const char *what) {
    free(dl_error);
    dl_error = NULL;
    wchar_t *msg = NULL;
    FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err, 0, (LPWSTR)&msg, 0, NULL);
    char *u = msg ? kitty_win32_wide_to_utf8(msg) : NULL;
    if (msg) LocalFree(msg);
    size_t n = strlen(what) + (u ? strlen(u) : 0) + 64;
    dl_error = malloc(n);
    if (dl_error) snprintf(dl_error, n, "%s: %s (error %lu)", what, u ? u : "unknown error", (unsigned long)err);
    free(u);
}

static wchar_t *
own_module_dir(void) {
    HMODULE self = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(void *)own_module_dir, &self))
        return NULL;
    size_t cap = MAX_PATH;
    while (true) {
        wchar_t *buf = malloc(sizeof(wchar_t) * cap);
        if (!buf) return NULL;
        DWORD n = GetModuleFileNameW(self, buf, (DWORD)cap);
        if (n == 0) {
            free(buf);
            return NULL;
        }
        if (n < cap) {
            wchar_t *slash = wcsrchr(buf, L'\\');
            if (slash) *slash = 0;
            return buf;
        }
        free(buf);
        if (cap > (size_t)MAXDWORD / 2) return NULL;
        cap *= 2;
    }
}

void *
dlopen(const char *path, int flags) {
    (void)flags;
    if (!path) return GetModuleHandleW(NULL);
    wchar_t *w = kitty_win32_utf8_to_wide(path);
    if (!w) {
        set_dl_error(ERROR_INVALID_NAME, path);
        return NULL;
    }
    HMODULE h = NULL;
    bool bare = !wcschr(w, L'\\') && !wcschr(w, L'/');
    if (bare) {
        // Silkie's own libraries live next to the module loading them
        wchar_t *dir = own_module_dir();
        if (dir) {
            size_t n = wcslen(dir) + wcslen(w) + 2;
            wchar_t *full = malloc(sizeof(wchar_t) * n);
            if (full) {
                swprintf(full, n, L"%ls\\%ls", dir, w);
                if (GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES)
                    h = LoadLibraryExW(full, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
                free(full);
            }
            free(dir);
        }
        if (!h) h = LoadLibraryW(w);
    } else {
        for (wchar_t *p = w; *p; p++)
            if (*p == L'/') *p = L'\\';
        h = LoadLibraryExW(w, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    }
    DWORD err = GetLastError();
    free(w);
    if (!h) set_dl_error(err, path);
    return h;
}

void *
dlsym(void *handle, const char *name) {
    FARPROC p = NULL;
    if (handle) p = GetProcAddress((HMODULE)handle, name);
    else {
        // RTLD_DEFAULT: every module in the process
        DWORD needed = 0;
        HMODULE *mods = NULL;
        size_t cap = 256;
        while (true) {
            free(mods);
            mods = malloc(cap * sizeof(HMODULE));
            if (!mods || !EnumProcessModules(GetCurrentProcess(), mods, (DWORD)(cap * sizeof(HMODULE)), &needed)) break;
            if (needed <= cap * sizeof(HMODULE)) break;
            cap = needed / sizeof(HMODULE) + 16;
        }
        if (mods) {
            for (size_t i = 0; i < needed / sizeof(HMODULE) && !p; i++) p = GetProcAddress(mods[i], name);
            free(mods);
        }
    }
    if (!p) set_dl_error(GetLastError() ? GetLastError() : ERROR_PROC_NOT_FOUND, name);
    void *ans;
    memcpy(&ans, &p, sizeof(ans));
    return ans;
}

int
dlclose(void *handle) {
    if (!handle || handle == (void *)GetModuleHandleW(NULL)) return 0;
    return FreeLibrary((HMODULE)handle) ? 0 : -1;
}

char *
dlerror(void) {
    // Like dlerror(), the message is returned once; it stays valid until the next call
    static _Thread_local char *returned = NULL;
    free(returned);
    returned = dl_error;
    dl_error = NULL;
    return returned;
}
// }}}

// Memory mapping {{{
void *
mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset) {
    (void)addr;
    if (!len) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (flags & MAP_ANONYMOUS) {
        DWORD p = (prot & PROT_WRITE) ? PAGE_READWRITE : (prot & PROT_READ) ? PAGE_READONLY : PAGE_NOACCESS;
        void *ans = VirtualAlloc(NULL, len, MEM_RESERVE | MEM_COMMIT, p);
        if (!ans) {
            kitty_win32_set_errno(GetLastError());
            return MAP_FAILED;
        }
        return ans;
    }
    HANDLE fh = (HANDLE)_get_osfhandle(fd);
    if (fh == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return MAP_FAILED;
    }
    bool writable = (prot & PROT_WRITE) != 0, priv = (flags & MAP_PRIVATE) != 0;
    DWORD page = writable ? (priv ? PAGE_WRITECOPY : PAGE_READWRITE) : PAGE_READONLY;
    uint64_t end = (uint64_t)offset + len;
    // Map only as much as asked for; a writable shared mapping extends the file
    // to cover it, as touching it would on POSIX after ftruncate().
    HANDLE m = CreateFileMappingW(fh, NULL, page, writable && !priv ? (DWORD)(end >> 32) : 0, writable && !priv ? (DWORD)(end & 0xffffffff) : 0, NULL);
    if (!m) {
        kitty_win32_set_errno(GetLastError());
        return MAP_FAILED;
    }
    DWORD access = writable ? (priv ? FILE_MAP_COPY : FILE_MAP_WRITE) : FILE_MAP_READ;
    void *ans = MapViewOfFile(m, access, (DWORD)((uint64_t)offset >> 32), (DWORD)((uint64_t)offset & 0xffffffff), len);
    DWORD err = GetLastError();
    CloseHandle(m);  // the view keeps the mapping object alive
    if (!ans) {
        kitty_win32_set_errno(err);
        return MAP_FAILED;
    }
    return ans;
}

int
munmap(void *addr, size_t len) {
    (void)len;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(addr, &mbi, sizeof(mbi)) || mbi.AllocationBase != addr) {
        // Only whole mappings can be unmapped on Windows
        errno = EINVAL;
        return -1;
    }
    BOOL ok = mbi.Type == MEM_MAPPED ? UnmapViewOfFile(addr) : VirtualFree(addr, 0, MEM_RELEASE);
    if (ok) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
mlock(const void *addr, size_t len) {
    if (VirtualLock((LPVOID)addr, len)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
munlock(const void *addr, size_t len) {
    if (VirtualUnlock((LPVOID)addr, len)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
madvise(void *addr, size_t len, int advice) {
    if (advice == MADV_DONTNEED) {
        // Private anonymous pages read back as zeros after MADV_DONTNEED on Linux:
        // decommit and recommit them, which zeroes them.
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(addr, &mbi, sizeof(mbi)) && mbi.Type == MEM_PRIVATE) {
            if (!VirtualFree(addr, len, MEM_DECOMMIT) || !VirtualAlloc(addr, len, MEM_COMMIT, mbi.Protect)) {
                kitty_win32_set_errno(GetLastError());
                return -1;
            }
        }
        return 0;
    }
    // The rest are hints
    return 0;
}

// POSIX shared memory objects are files in a directory of the user's
// temporary directory, created temporary so that they stay in the cache. The
// name is used as given, without its leading slash. Kittens that send images
// through shared memory create them the same way.
static wchar_t *
shm_path(const char *name) {
    while (*name == '/') name++;
    if (!*name || strchr(name, '/') || strchr(name, '\\')) {
        errno = EINVAL;
        return NULL;
    }
    wchar_t tmp[MAX_PATH + 1];  // GetTempPathW() returns at most MAX_PATH+1 characters
    DWORD n = GetTempPathW(MAX_PATH + 1, tmp);
    if (!n) {
        kitty_win32_set_errno(GetLastError());
        return NULL;
    }
    wchar_t *wname = kitty_win32_utf8_to_wide(name);
    if (!wname) return NULL;
    size_t len = n + wcslen(L"silkie-shm\\") + wcslen(wname) + 1;
    wchar_t *ans = malloc(len * sizeof(wchar_t));
    if (!ans) {
        free(wname);
        errno = ENOMEM;
        return NULL;
    }
    swprintf(ans, len, L"%lssilkie-shm", tmp);
    CreateDirectoryW(ans, NULL);
    swprintf(ans, len, L"%lssilkie-shm\\%ls", tmp, wname);
    free(wname);
    return ans;
}

int
shm_open(const char *name, int flags, mode_t mode) {
    (void)mode;
    wchar_t *p = shm_path(name);
    if (!p) return -1;
    DWORD access = (flags & O_ACCMODE) == O_RDONLY ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE;
    DWORD disposition = (flags & O_CREAT) ? ((flags & O_EXCL) ? CREATE_NEW : OPEN_ALWAYS) : OPEN_EXISTING;
    HANDLE h = CreateFileW(
        p, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition, FILE_ATTRIBUTE_TEMPORARY | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, NULL);
    DWORD err = GetLastError();
    free(p);
    if (h == INVALID_HANDLE_VALUE) {
        kitty_win32_set_errno(err);
        return -1;
    }
    if (flags & O_TRUNC) {
        FILE_END_OF_FILE_INFO eof = {0};
        SetFileInformationByHandle(h, FileEndOfFileInfo, &eof, sizeof(eof));
    }
    int fd = _open_osfhandle((intptr_t)h, _O_BINARY | _O_NOINHERIT | ((flags & O_ACCMODE) == O_RDONLY ? _O_RDONLY : 0));
    if (fd < 0) {
        CloseHandle(h);
        errno = EMFILE;
    }
    return fd;
}

int
shm_unlink(const char *name) {
    wchar_t *p = shm_path(name);
    if (!p) return -1;
    char *u = kitty_win32_wide_to_utf8(p);
    free(p);
    if (!u) return -1;
    int ret = unlink(u);
    free(u);
    return ret;
}
// }}}

// Signals {{{
static SRWLOCK signals_lock = SRWLOCK_INIT;
static struct sigaction signal_actions[KITTY_NSIG];
static bool console_handler_installed = false;

static bool
has_handler(int sig) {
    const struct sigaction *a = signal_actions + sig;
    if (a->sa_flags & SA_SIGINFO) return a->sa_sigaction != NULL;
    return a->sa_handler != NULL && a->sa_handler != SIG_DFL && a->sa_handler != SIG_IGN;
}

void
kitty_win32_raise_signal(const siginfo_t *info) {
    int sig = info->si_signo;
    if (sig <= 0 || sig >= KITTY_NSIG) return;
    AcquireSRWLockShared(&signals_lock);
    struct sigaction a = signal_actions[sig];
    bool handled = has_handler(sig);
    ReleaseSRWLockShared(&signals_lock);
    if (!handled) return;
    siginfo_t copy = *info;
    if (a.sa_flags & SA_SIGINFO) a.sa_sigaction(sig, &copy, NULL);
    else a.sa_handler(sig);
}

static BOOL WINAPI
console_ctrl_handler(DWORD type) {
    int sig;
    switch (type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT: sig = SIGINT; break;
        case CTRL_CLOSE_EVENT: sig = SIGHUP; break;
        case CTRL_LOGOFF_EVENT:
        case CTRL_SHUTDOWN_EVENT: sig = SIGTERM; break;
        default: return FALSE;
    }
    AcquireSRWLockShared(&signals_lock);
    bool handled = has_handler(sig);
    ReleaseSRWLockShared(&signals_lock);
    if (!handled) return FALSE;
    siginfo_t info = {.si_signo = sig, .si_code = SI_USER, .si_pid = getpid()};
    kitty_win32_raise_signal(&info);
    return TRUE;
}

int
sigaction(int sig, const struct sigaction *act, struct sigaction *old) {
    if (sig <= 0 || sig >= KITTY_NSIG || sig == SIGKILL || sig == SIGSTOP) {
        errno = EINVAL;
        return -1;
    }
    AcquireSRWLockExclusive(&signals_lock);
    if (old) *old = signal_actions[sig];
    if (act) signal_actions[sig] = *act;
    bool install = act && !console_handler_installed && (sig == SIGINT || sig == SIGHUP || sig == SIGTERM);
    if (install) console_handler_installed = true;
    ReleaseSRWLockExclusive(&signals_lock);
    if (install) SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    return 0;
}

#undef signal
kitty_sighandler_t
kitty_signal(int sig, kitty_sighandler_t handler) {
    switch (sig) {
        case SIGINT:
        case SIGILL:
        case SIGFPE:
        case SIGSEGV:
        case SIGTERM:
        case SIGBREAK:
        case SIGABRT: {
            // Also through the table, as the console control handler delivers SIGINT and SIGTERM from it
            struct sigaction act = {.sa_handler = handler}, old = {0};
            sigaction(sig, &act, &old);
            signal(sig, handler);
            return old.sa_handler;
        }
        default: {
            if (sig <= 0 || sig >= KITTY_NSIG || sig == SIGKILL || sig == SIGSTOP) {
                errno = EINVAL;
                return SIG_ERR;
            }
            struct sigaction act = {.sa_handler = handler}, old = {0};
            sigaction(sig, &act, &old);
            return old.sa_handler;
        }
    }
}
#define signal kitty_signal
// }}}

// Processes {{{
typedef struct {
    pid_t pid;
    HANDLE process, job, wait;
    int status;
    bool exited;
} ChildProcess;

static SRWLOCK children_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE children_changed = CONDITION_VARIABLE_INIT;
static ChildProcess *children = NULL;
static size_t children_count = 0, children_capacity = 0;

static ChildProcess *
find_child(pid_t pid) {
    for (size_t i = 0; i < children_count; i++)
        if (children[i].pid == pid) return children + i;
    return NULL;
}

static void CALLBACK
on_child_exit(PVOID param, BOOLEAN timed_out) {
    (void)timed_out;
    pid_t pid = (pid_t)(intptr_t)param;
    DWORD code = 0;
    AcquireSRWLockExclusive(&children_lock);
    ChildProcess *c = find_child(pid);
    if (c) {
        if (!GetExitCodeProcess(c->process, &code)) code = (DWORD)-1;
        c->status = (int)code;
        c->exited = true;
    }
    ReleaseSRWLockExclusive(&children_lock);
    WakeAllConditionVariable(&children_changed);
    if (c) {
        siginfo_t info = {.si_signo = SIGCHLD, .si_code = CLD_EXITED, .si_pid = pid, .si_status = (int)code};
        kitty_win32_raise_signal(&info);
    }
}

bool
kitty_win32_register_child(pid_t pid, HANDLE process, HANDLE job) {
    AcquireSRWLockExclusive(&children_lock);
    if (children_count >= children_capacity) {
        size_t cap = children_capacity ? children_capacity * 2 : 16;
        ChildProcess *n = cap > SIZE_MAX / sizeof(ChildProcess) ? NULL : realloc(children, cap * sizeof(ChildProcess));
        if (!n) {
            ReleaseSRWLockExclusive(&children_lock);
            errno = ENOMEM;
            return false;
        }
        children = n;
        children_capacity = cap;
    }
    ChildProcess *c = children + children_count++;
    *c = (ChildProcess){.pid = pid, .process = process, .job = job};
    ReleaseSRWLockExclusive(&children_lock);
    // The callback looks the child up by pid, so it is registered after the entry exists
    HANDLE wait = NULL;
    if (!RegisterWaitForSingleObject(&wait, process, on_child_exit, (PVOID)(intptr_t)pid, INFINITE, WT_EXECUTEONLYONCE)) {
        kitty_win32_set_errno(GetLastError());
        AcquireSRWLockExclusive(&children_lock);
        for (size_t i = 0; i < children_count; i++) {
            if (children[i].pid == pid) {
                children[i] = children[--children_count];
                break;
            }
        }
        ReleaseSRWLockExclusive(&children_lock);
        return false;
    }
    AcquireSRWLockExclusive(&children_lock);
    if ((c = find_child(pid))) c->wait = wait;
    ReleaseSRWLockExclusive(&children_lock);
    return true;
}

pid_t
waitpid(pid_t pid, int *status, int options) {
    AcquireSRWLockExclusive(&children_lock);
    while (true) {
        bool any = false;
        for (size_t i = 0; i < children_count; i++) {
            ChildProcess *c = children + i;
            // pid 0 (the caller's process group) is every child: they are all in Silkie's
            bool matches = pid <= 0 ? (pid >= -1 || c->pid == -pid) : c->pid == pid;
            if (!matches) continue;
            any = true;
            if (!c->exited) continue;
            ChildProcess done = *c;
            children[i] = children[--children_count];
            ReleaseSRWLockExclusive(&children_lock);
            if (done.wait) UnregisterWaitEx(done.wait, NULL);
            CloseHandle(done.process);
            if (done.job) CloseHandle(done.job);
            if (status) *status = done.status;
            return done.pid;
        }
        if (!any) {
            ReleaseSRWLockExclusive(&children_lock);
            errno = ECHILD;
            return -1;
        }
        if (options & WNOHANG) {
            ReleaseSRWLockExclusive(&children_lock);
            return 0;
        }
        SleepConditionVariableSRW(&children_changed, &children_lock, INFINITE, 0);
    }
}

static bool
is_terminating_signal(int sig) {
    switch (sig) {
        case SIGHUP:
        case SIGINT:
        case SIGQUIT:
        case SIGKILL:
        case SIGTERM:
        case SIGABRT:
        case SIGPIPE:
        case SIGALRM: return true;
        default: return false;
    }
}

int
kill(pid_t pid, int sig) {
    if (sig < 0 || sig >= KITTY_NSIG) {
        errno = EINVAL;
        return -1;
    }
    if (pid == -1 || pid == 0) {
        // Signalling every process, or the whole of Silkie's own group, is not done
        errno = EPERM;
        return -1;
    }
    if (pid == getpid() || pid == -getpid()) {
        if (!sig) return 0;
        siginfo_t info = {.si_signo = sig, .si_code = SI_USER, .si_pid = getpid()};
        AcquireSRWLockShared(&signals_lock);
        bool handled = has_handler(sig);
        ReleaseSRWLockShared(&signals_lock);
        if (handled) kitty_win32_raise_signal(&info);
        else if (is_terminating_signal(sig)) ExitProcess(128 + (UINT)sig);
        return 0;
    }
    bool group = pid < 0;
    pid_t target = group ? -pid : pid;
    HANDLE process = NULL, job = NULL;
    bool owned = false;
    AcquireSRWLockShared(&children_lock);
    ChildProcess *c = find_child(target);
    if (c) {
        if (c->exited) {
            // A zombie still exists until it is reaped, signals to it are ignored
            ReleaseSRWLockShared(&children_lock);
            return 0;
        }
        DuplicateHandle(GetCurrentProcess(), c->process, GetCurrentProcess(), &process, 0, FALSE, DUPLICATE_SAME_ACCESS);
        if (c->job) DuplicateHandle(GetCurrentProcess(), c->job, GetCurrentProcess(), &job, 0, FALSE, DUPLICATE_SAME_ACCESS);
        owned = true;
    }
    ReleaseSRWLockShared(&children_lock);
    if (!process) {
        process = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, (DWORD)target);
        if (!process) {
            DWORD err = GetLastError();
            errno = err == ERROR_ACCESS_DENIED ? EPERM : ESRCH;
            return -1;
        }
        DWORD code;
        if (GetExitCodeProcess(process, &code) && code != STILL_ACTIVE) {
            CloseHandle(process);
            errno = ESRCH;
            return -1;
        }
        owned = true;
    }
    int ret = 0;
    if (!sig) {
        // Existence check only
    } else if (is_terminating_signal(sig)) {
        BOOL ok = group && job ? TerminateJobObject(job, 128 + (UINT)sig) : TerminateProcess(process, 128 + (UINT)sig);
        if (!ok) {
            kitty_win32_set_errno(GetLastError());
            ret = -1;
        }
    } else if (sig == SIGCHLD || sig == SIGWINCH || sig == SIGCONT) {
        // Ignored by default on POSIX; a ConPTY child learns of size changes from the console
    } else {
        // Stopping a process or delivering a user signal has no Windows equivalent
        errno = ENOSYS;
        ret = -1;
    }
    if (owned) {
        CloseHandle(process);
        if (job) CloseHandle(job);
    }
    return ret;
}

int
killpg(pid_t pgrp, int sig) {
    return kill(-pgrp, sig);
}

int
sigqueue(pid_t pid, int sig, const union sigval value) {
    if (pid == getpid()) {
        siginfo_t info = {.si_signo = sig, .si_code = SI_QUEUE, .si_pid = getpid(), .si_value = value};
        kitty_win32_raise_signal(&info);
        return 0;
    }
    return kill(pid, sig);
}

// Every process Silkie starts leads its own session and group
pid_t
getsid(pid_t pid) {
    return pid ? pid : getpid();
}

pid_t
getpgid(pid_t pid) {
    return pid ? pid : getpid();
}

pid_t
setsid(void) {
    return getpid();
}

static ULONGLONG
process_start_time(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    FILETIME created, exited, kernel, user;
    ULONGLONG ans = 0;
    if (GetProcessTimes(h, &created, &exited, &kernel, &user)) ans = ((ULONGLONG)created.dwHighDateTime << 32) | created.dwLowDateTime;
    CloseHandle(h);
    return ans;
}

// A console has no foreground process group. The process the user is
// talking to is taken to be the newest one at each level of the tree under
// the console's first process: the shell, the program the shell runs, and so
// on. A child must have started after its parent, since Windows reuses the
// numbers of processes that have exited.
pid_t
tcgetpgrp(int fd) {
    pid_t root = kitty_conpty_root_pid(fd);
    if (root <= 0) {
        errno = ENOTTY;
        return -1;
    }
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return root;
    struct { DWORD pid, ppid; } *procs = NULL;
    size_t count = 0, cap = 0;
    PROCESSENTRY32W e = {.dwSize = sizeof(e)};
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 512;
            void *n = realloc(procs, ncap * sizeof(*procs));
            if (!n) break;
            procs = n;
            cap = ncap;
        }
        procs[count].pid = e.th32ProcessID;
        procs[count++].ppid = e.th32ParentProcessID;
    }
    CloseHandle(snap);
    DWORD current = (DWORD)root;
    ULONGLONG current_start = process_start_time(current);
    for (size_t depth = 0; depth < count; depth++) {
        DWORD best = 0;
        ULONGLONG best_start = 0;
        for (size_t i = 0; i < count; i++) {
            if (procs[i].ppid != current || procs[i].pid == current) continue;
            ULONGLONG start = process_start_time(procs[i].pid);
            if (start && start >= current_start && start > best_start) {
                best = procs[i].pid;
                best_start = start;
            }
        }
        if (!best) break;
        current = best;
        current_start = best_start;
    }
    free(procs);
    return (pid_t)current;
}

pid_t
getppid(void) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W e = {.dwSize = sizeof(e)};
    DWORD me = GetCurrentProcessId(), ans = 0;
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (e.th32ProcessID == me) {
            ans = e.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(snap);
    return (pid_t)ans;
}

int
ioctl(int fd, unsigned long request, ...) {
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    bool handled = false;
    int ret = kitty_conpty_ioctl(fd, request, arg, &handled);
    if (handled) return ret;
    if (request == FIONREAD && kitty_is_socket(fd)) {
        u_long n = 0;
        if (ioctlsocket(SOCK(fd), FIONREAD, &n) != 0) {
            kitty_set_errno_from_wsa();
            return -1;
        }
        *(int *)arg = n > INT_MAX ? INT_MAX : (int)n;
        return 0;
    }
    errno = ENOTTY;
    return -1;
}
// }}}

int
symlink(const char *target, const char *path) {
    RAII_WIDE(wt, target);
    RAII_WIDE(wp, path);
    for (wchar_t *p = wt; *p; p++)
        if (*p == L'/') *p = L'\\';
    DWORD attrs = GetFileAttributesW(wt);
    DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) flags |= SYMBOLIC_LINK_FLAG_DIRECTORY;
    if (CreateSymbolicLinkW(wp, wt, flags)) return 0;
    kitty_win32_set_errno(GetLastError());
    return -1;
}

int
symlinkat(const char *target, int dirfd, const char *path) {
    if (dirfd != AT_FDCWD) {
        errno = ENOSYS;
        return -1;
    }
    return symlink(target, path);
}

// Users {{{
// The SID of the user a process runs as, malloc()ed
static TOKEN_USER *
process_user(HANDLE process) {
    HANDLE token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return NULL;
    DWORD n = 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &n);
    TOKEN_USER *ans = n ? malloc(n) : NULL;
    if (ans && !GetTokenInformation(token, TokenUser, ans, n, &n)) {
        free(ans);
        ans = NULL;
    }
    CloseHandle(token);
    return ans;
}

int
getpeereid(int fd, uid_t *euid, gid_t *egid) {
    ULONG pid = 0;
    DWORD got = 0;
    if (WSAIoctl(SOCK(fd), SIO_AF_UNIX_GETPEERPID, NULL, 0, &pid, sizeof(pid), &got, NULL, NULL) != 0) {
        kitty_set_errno_from_wsa();
        return -1;
    }
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) {
        errno = EPERM;
        return -1;
    }
    TOKEN_USER *peer = process_user(p), *me = process_user(GetCurrentProcess());
    CloseHandle(p);
    if (!peer || !me) {
        free(peer);
        free(me);
        errno = EPERM;
        return -1;
    }
    bool same = EqualSid(peer->User.Sid, me->User.Sid);
    free(peer);
    free(me);
    *euid = same ? geteuid() : geteuid() + 1;
    *egid = same ? getegid() : getegid() + 1;
    return 0;
}

static struct passwd the_user;

static char *
env_utf8(const wchar_t *name) {
    DWORD n = GetEnvironmentVariableW(name, NULL, 0);
    if (!n) return NULL;
    wchar_t *w = malloc(sizeof(wchar_t) * n);
    if (!w) return NULL;
    char *ans = GetEnvironmentVariableW(name, w, n) ? kitty_win32_wide_to_utf8(w) : NULL;
    free(w);
    return ans;
}

struct passwd *
getpwuid(uid_t uid) {
    if (uid != geteuid()) {
        errno = ENOENT;
        return NULL;
    }
    free(the_user.pw_name);
    free(the_user.pw_dir);
    free(the_user.pw_shell);
    the_user.pw_name = env_utf8(L"USERNAME");
    the_user.pw_dir = env_utf8(L"USERPROFILE");
    the_user.pw_shell = env_utf8(L"COMSPEC");
    the_user.pw_passwd = (char *)"";
    the_user.pw_gecos = the_user.pw_name;
    the_user.pw_uid = geteuid();
    the_user.pw_gid = getegid();
    if (!the_user.pw_name || !the_user.pw_dir) {
        errno = ENOENT;
        return NULL;
    }
    if (!the_user.pw_shell) the_user.pw_shell = strdup("cmd.exe");
    return &the_user;
}

struct passwd *
getpwnam(const char *name) {
    struct passwd *me = getpwuid(geteuid());
    if (me && _stricmp(me->pw_name, name) == 0) return me;
    errno = ENOENT;
    return NULL;
}
// }}}

// Miscellaneous {{{
long
sysconf(int name) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    switch (name) {
        case _SC_PAGESIZE: return (long)si.dwPageSize;
        case _SC_NPROCESSORS_ONLN: return (long)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        case _SC_OPEN_MAX: return -1;  // no limit
        default: errno = EINVAL; return -1;
    }
}

void *
memmem(const void *haystack, size_t hlen, const void *needle, size_t nlen) {
    if (!nlen) return (void *)haystack;
    if (nlen > hlen) return NULL;
    const unsigned char *h = haystack, *n = needle;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        const unsigned char *p = memchr(h + i, n[0], hlen - nlen - i + 1);
        if (!p) return NULL;
        i = (size_t)(p - h);
        if (memcmp(p, n, nlen) == 0) return (void *)p;
    }
    return NULL;
}

struct kitty_DIR {
    HANDLE find;
    WIN32_FIND_DATAW data;
    bool pending;
    struct dirent ent;
};

DIR *
opendir(const char *path) {
    wchar_t *w = kitty_win32_utf8_to_wide(path);
    if (!w) return NULL;
    size_t n = wcslen(w);
    wchar_t *pattern = malloc(sizeof(wchar_t) * (n + 3));
    if (!pattern) {
        free(w);
        errno = ENOMEM;
        return NULL;
    }
    memcpy(pattern, w, n * sizeof(wchar_t));
    free(w);
    if (n && pattern[n - 1] != L'\\' && pattern[n - 1] != L'/') pattern[n++] = L'\\';
    pattern[n++] = L'*';
    pattern[n] = 0;
    DIR *d = calloc(1, sizeof(DIR));
    if (!d) {
        free(pattern);
        errno = ENOMEM;
        return NULL;
    }
    d->find = FindFirstFileExW(pattern, FindExInfoBasic, &d->data, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
    DWORD err = GetLastError();
    free(pattern);
    if (d->find == INVALID_HANDLE_VALUE) {
        free(d);
        kitty_win32_set_errno(err);
        return NULL;
    }
    d->pending = true;
    return d;
}

struct dirent *
readdir(DIR *d) {
    if (!d->pending) {
        if (!FindNextFileW(d->find, &d->data)) {
            if (GetLastError() != ERROR_NO_MORE_FILES) kitty_win32_set_errno(GetLastError());
            return NULL;
        }
    }
    d->pending = false;
    free(d->ent.d_name);
    d->ent.d_name = kitty_win32_wide_to_utf8(d->data.cFileName);
    if (!d->ent.d_name) return NULL;
    DWORD a = d->data.dwFileAttributes;
    d->ent.d_type = (a & FILE_ATTRIBUTE_REPARSE_POINT) && d->data.dwReserved0 == IO_REPARSE_TAG_SYMLINK ? DT_LNK
                    : (a & FILE_ATTRIBUTE_DIRECTORY)                                                  ? DT_DIR
                                                                                                      : DT_REG;
    return &d->ent;
}

int
closedir(DIR *d) {
    FindClose(d->find);
    free(d->ent.d_name);
    free(d);
    return 0;
}

static int
fold(int c, int flags) {
    return (flags & FNM_CASEFOLD) ? tolower(c) : c;
}

// Matches one bracket expression at p against c. Returns the pattern position
// after the expression, or NULL if the expression is malformed (then the '['
// is an ordinary character).
static const char *
match_bracket(const char *p, int c, int flags, bool *matched) {
    bool negate = *p == '!' || *p == '^';
    if (negate) p++;
    bool found = false, first = true;
    while (*p && (first || *p != ']')) {
        first = false;
        int lo = (unsigned char)*p;
        if (lo == '\\' && !(flags & FNM_NOESCAPE) && p[1]) lo = (unsigned char)*++p;
        p++;
        int hi = lo;
        if (*p == '-' && p[1] && p[1] != ']') {
            hi = (unsigned char)p[1];
            if (hi == '\\' && !(flags & FNM_NOESCAPE) && p[2]) {
                hi = (unsigned char)p[2];
                p++;
            }
            p += 2;
        }
        if (fold(lo, flags) <= fold(c, flags) && fold(c, flags) <= fold(hi, flags)) found = true;
    }
    if (*p != ']') return NULL;
    *matched = found != negate;
    return p + 1;
}

int
fnmatch(const char *pattern, const char *string, int flags) {
    const char *p = pattern, *s = string, *star_p = NULL, *star_s = NULL;
    while (*s) {
        bool leading_period = *s == '.' && (flags & FNM_PERIOD) && (s == string || ((flags & FNM_PATHNAME) && s[-1] == '/'));
        if (*p == '*' && !leading_period) {
            while (*p == '*') p++;
            star_p = p;
            star_s = s;
            continue;
        }
        bool ok = false;
        const char *next = p + 1;
        if (*p == '?') ok = !leading_period && !((flags & FNM_PATHNAME) && *s == '/');
        else if (*p == '[') {
            bool m = false;
            const char *after = match_bracket(p + 1, (unsigned char)*s, flags, &m);
            if (after) {
                ok = m && !leading_period && !((flags & FNM_PATHNAME) && *s == '/');
                next = after;
            } else ok = *s == '[';
        } else if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1]) {
            ok = fold((unsigned char)p[1], flags) == fold((unsigned char)*s, flags);
            next = p + 2;
        } else if (*p) ok = fold((unsigned char)*p, flags) == fold((unsigned char)*s, flags);
        if (ok) {
            p = next;
            s++;
            continue;
        }
        // Backtrack: let the last '*' absorb one more character
        if (star_p && *star_s && !((flags & FNM_PATHNAME) && *star_s == '/')) {
            p = star_p;
            s = ++star_s;
            continue;
        }
        return FNM_NOMATCH;
    }
    while (*p == '*') p++;
    return *p ? FNM_NOMATCH : 0;
}
// }}}

#endif  // _WIN32

// Crash reports {{{
// Windows writes nothing when a program crashes. When a fault reaches no
// handler, its stack is written to stderr as module+offset, which
// llvm-symbolizer turns into source lines given the module's PDB:
//   llvm-symbolizer --obj=kitty/fast_data_types.pyd 0x1234
// Static, so that a stack overflow can be reported: the handler then runs on
// what little of the stack is left. Only the first thread to crash uses them.
// A module's path is at most 32767 UTF-16 units, and the line holds the path
// in UTF-8 and two numbers.
static wchar_t crash_path[32768];
static char crash_line[32768 * 3 + 64];
static LONG crash_reported = 0;

static void
write_frame(HANDLE err, size_t n, DWORD64 pc) {
    HMODULE module = NULL;
    char *line = crash_line;
    wchar_t *path = crash_path;
    int len;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(uintptr_t)pc, &module) &&
        GetModuleFileNameW(module, path, (DWORD)(sizeof(crash_path) / sizeof(crash_path[0])))) {
        len = snprintf(line, sizeof(crash_line), "  #%zu %ls+0x%llx\n", n, path, (unsigned long long)(pc - (DWORD64)(uintptr_t)module));
    } else len = snprintf(line, sizeof(crash_line), "  #%zu 0x%llx\n", n, (unsigned long long)pc);
    DWORD written;
    if (len > 0) WriteFile(err, line, (DWORD)len, &written, NULL);
}

static LONG WINAPI
report_crash(EXCEPTION_POINTERS *ep) {
    if (InterlockedExchange(&crash_reported, 1)) return EXCEPTION_CONTINUE_SEARCH;
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    char head[128];  // holds the fixed text and two hex numbers
    int len = snprintf(
        head, sizeof(head), "Fatal exception 0x%08lx at 0x%llx, stack:\n", (unsigned long)ep->ExceptionRecord->ExceptionCode,
        (unsigned long long)(uintptr_t)ep->ExceptionRecord->ExceptionAddress);
    DWORD written;
    if (len > 0) WriteFile(err, head, (DWORD)len, &written, NULL);
    CONTEXT ctx = *ep->ContextRecord;
    for (size_t n = 0;; n++) {
#if defined(_M_ARM64)
        DWORD64 pc = ctx.Pc;
#else
        DWORD64 pc = ctx.Rip;
#endif
#if defined(_M_ARM64)
        if (!pc && !n) {
            // A call through a null pointer: the caller is in the link register
            write_frame(err, n, 0);
            pc = ctx.Pc = ctx.Lr;
            n++;
        }
#endif
        if (!pc) break;
        write_frame(err, n, pc);
        DWORD64 image_base;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &image_base, NULL);
        if (!fn) break;  // a leaf function or code with no unwind data: the walk ends here
        void *handler_data;
        DWORD64 establisher;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, pc, fn, &ctx, &handler_data, &establisher, NULL);
        if (n > 4096) break;  // a corrupted stack can unwind in a cycle
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// The C runtime ends the process when a function is given a bad argument,
// such as a descriptor that is not open, where POSIX fails with an error. The
// call is reported, with its stack, and then fails with EINVAL or EBADF as it
// would on POSIX.
static void
invalid_parameter(const wchar_t *expression, const wchar_t *function, const wchar_t *file, unsigned int line, uintptr_t reserved) {
    (void)expression;
    (void)function;
    (void)file;
    (void)line;
    (void)reserved;
    static const char msg[] = "Invalid argument to a C runtime function, stack:\n";
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    DWORD written;
    WriteFile(err, msg, sizeof(msg) - 1, &written, NULL);
    void *frames[62];  // the most RtlCaptureStackBackTrace() returns on older Windows
    USHORT n = RtlCaptureStackBackTrace(1, (DWORD)(sizeof(frames) / sizeof(frames[0])), frames, NULL);
    // The buffers are shared with the crash reporter; reports of bad arguments
    // from several threads at once may interleave, which costs only legibility
    for (USHORT i = 0; i < n; i++) write_frame(err, i, (DWORD64)(uintptr_t)frames[i]);
}

static BOOL CALLBACK
install_crash_reporter(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    SetUnhandledExceptionFilter(report_crash);
    _set_invalid_parameter_handler(invalid_parameter);
    return TRUE;
}

void
kitty_win32_install_crash_reporter(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, install_crash_reporter, NULL, NULL);
}
// }}}
