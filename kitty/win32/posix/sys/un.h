/*
 * sys/un.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * AF_UNIX sockets exist on Windows 10 1803 and later; struct sockaddr_un is in
 * <afunix.h>. Abstract (leading NUL) addresses are supported by Windows too.
 */

#pragma once
#include "socket.h"
