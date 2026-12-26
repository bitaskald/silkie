/*
 * poll.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * poll() over WSAPoll(), so only sockets can be polled. struct pollfd keeps
 * POSIX's int fd (a negative fd is skipped, as POSIX says) instead of Winsock's
 * SOCKET; the event bits are Winsock's own values, spelled exactly as
 * <winsock2.h> spells them so that both headers can be included.
 */

#pragma once
#include "_kitty_posix.h"

#ifndef POLLRDNORM
#define POLLRDNORM 0x0100
#define POLLRDBAND 0x0200
#define POLLIN (POLLRDNORM | POLLRDBAND)
#define POLLPRI 0x0400

#define POLLWRNORM 0x0010
#define POLLOUT (POLLWRNORM)
#define POLLWRBAND 0x0020

#define POLLERR 0x0001
#define POLLHUP 0x0002
#define POLLNVAL 0x0004
#endif

typedef unsigned long nfds_t;

// <winsock2.h> has a struct pollfd of its own; sys/socket.h renames that one
// while including it.
struct pollfd {
    int fd;
    short events;
    short revents;
};

KITTY_POSIX_API int poll(struct pollfd *fds, nfds_t nfds, int timeout);
