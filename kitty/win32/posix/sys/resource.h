/*
 * sys/resource.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 */

#pragma once
#include "../_kitty_posix.h"

#define PRIO_PROCESS 0
// Sets the calling thread's priority from a nice value (who must be 0)
KITTY_POSIX_API int setpriority(int which, int who, int prio);
