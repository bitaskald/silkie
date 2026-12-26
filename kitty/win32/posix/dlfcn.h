/*
 * dlfcn.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * dlopen() over LoadLibraryExW(): the name is UTF-8 and is converted, a bare
 * name such as "glfw-win32.dll" is searched for in the directory of Silkie's
 * native modules first, then in the default DLL search path.
 */

#pragma once
#include "_kitty_posix.h"

#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_GLOBAL 0
#define RTLD_LOCAL 0
#define RTLD_DEFAULT ((void *)0)

KITTY_POSIX_API void *dlopen(const char *path, int flags);
KITTY_POSIX_API void *dlsym(void *handle, const char *name);
KITTY_POSIX_API int dlclose(void *handle);
KITTY_POSIX_API char *dlerror(void);
