/*
 * sys/time.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 */

#pragma once
#include "../_kitty_posix.h"
#include "../sys/socket.h"  // struct timeval lives in winsock2.h

KITTY_POSIX_API int gettimeofday(struct timeval *tv, void *tz);
