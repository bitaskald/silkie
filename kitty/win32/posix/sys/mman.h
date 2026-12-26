/*
 * sys/mman.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * mmap() of anonymous memory (VirtualAlloc) and of files (file mappings).
 * POSIX shared memory objects (shm_open) are named file mappings with no file
 * behind them, see win32_posix.c.
 */

#pragma once
#include "../_kitty_posix.h"

#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#define MAP_ANON MAP_ANONYMOUS
#define MAP_FAILED ((void *)-1)
#define MADV_DONTNEED 4
#define MADV_WILLNEED 3
#define MADV_SEQUENTIAL 2
#define MADV_RANDOM 1
#define MADV_NORMAL 0

KITTY_POSIX_API void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset);
KITTY_POSIX_API int munmap(void *addr, size_t len);
KITTY_POSIX_API int mlock(const void *addr, size_t len);
KITTY_POSIX_API int munlock(const void *addr, size_t len);
KITTY_POSIX_API int madvise(void *addr, size_t len, int advice);
KITTY_POSIX_API int shm_open(const char *name, int flags, mode_t mode);
KITTY_POSIX_API int shm_unlink(const char *name);
