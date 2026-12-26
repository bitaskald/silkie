/*
 * pwd.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * The user database has one entry: the user Silkie runs as, with the profile
 * directory as its home and the command interpreter (COMSPEC) as its shell.
 * As with POSIX getpwuid(), the result is overwritten by the next call.
 */

#pragma once
#include "_kitty_posix.h"

struct passwd {
    char *pw_name, *pw_passwd, *pw_gecos, *pw_dir, *pw_shell;
    uid_t pw_uid;
    gid_t pw_gid;
};

KITTY_POSIX_API struct passwd *getpwuid(uid_t uid);
KITTY_POSIX_API struct passwd *getpwnam(const char *name);
