/*
 * dirent.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Directory listing over FindFirstFileW(). Names are returned as UTF-8 and
 * d_name grows to fit: it points into the DIR, valid until the next readdir().
 */

#pragma once
#include "_kitty_posix.h"

#define DT_UNKNOWN 0
#define DT_DIR 4
#define DT_REG 8
#define DT_LNK 10

struct dirent {
    unsigned char d_type;
    char *d_name;
};
typedef struct kitty_DIR DIR;

KITTY_POSIX_API DIR *opendir(const char *path);
KITTY_POSIX_API struct dirent *readdir(DIR *dir);
KITTY_POSIX_API int closedir(DIR *dir);
