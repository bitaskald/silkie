/*
 * sys/ioctl.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Only the window size requests exist, and only on the socket that carries a
 * child's ConPTY: TIOCSWINSZ resizes the pseudo console, TIOCGWINSZ reads back
 * the last size set. A pseudo console has no pixel size, ws_xpixel and
 * ws_ypixel are remembered and returned but not passed on.
 */

#pragma once
#include "../_kitty_posix.h"

struct winsize {
    unsigned short ws_row, ws_col, ws_xpixel, ws_ypixel;
};
#define TIOCGWINSZ 0x5413
#define TIOCSWINSZ 0x5414
#define TIOCSCTTY 0x540E
#ifndef FIONREAD
#define FIONREAD 0x4004667Fu  // Winsock's value
#endif

KITTY_POSIX_API int ioctl(int fd, unsigned long request, ...);
