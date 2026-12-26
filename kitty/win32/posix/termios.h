/*
 * termios.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Windows has no terminal line discipline. The types exist so that code which
 * manipulates a POSIX tty compiles; the functions fail with ENOTTY, which is
 * what POSIX returns for a descriptor that is not a terminal. A ConPTY is
 * always UTF-8 and always passes input through raw to the console host.
 */

#pragma once
#include "_kitty_posix.h"

typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int speed_t;
#define NCCS 32
struct termios {
    tcflag_t c_iflag, c_oflag, c_cflag, c_lflag;
    cc_t c_line;
    cc_t c_cc[NCCS];  // NCCS is a fixed part of the termios format
    speed_t c_ispeed, c_ospeed;
};
#define VINTR 0
#define VQUIT 1
#define VERASE 2
#define VKILL 3
#define VEOF 4
#define VTIME 5
#define VMIN 6
#define VSTART 8
#define VSTOP 9
#define VSUSP 10
#define VEOL 11
#define IUTF8 0040000
#define ICRNL 0000400
#define IXON 0002000
#define ECHO 0000010
#define ICANON 0000002
#define ISIG 0000001
#define IEXTEN 0100000
#define OPOST 0000001
#define TCSANOW 0
#define TCSADRAIN 1
#define TCSAFLUSH 2

static inline int
tcgetattr(int fd, struct termios *t) {
    (void)fd;
    (void)t;
    errno = ENOTTY;
    return -1;
}
static inline int
tcsetattr(int fd, int actions, const struct termios *t) {
    (void)fd;
    (void)actions;
    (void)t;
    errno = ENOTTY;
    return -1;
}
static inline void
cfmakeraw(struct termios *t) {
    (void)t;
}
