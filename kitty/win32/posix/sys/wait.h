/*
 * sys/wait.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * waitpid() for the processes Silkie spawned (see win32_posix.c). A Windows
 * process has no termination signal, only a 32 bit exit code, which is the
 * whole status: WIFEXITED() is always true and WEXITSTATUS() is the code.
 */

#pragma once
#include "../_kitty_posix.h"

#define WNOHANG 1
#define WUNTRACED 2
#define WIFEXITED(s) 1
#define WEXITSTATUS(s) (s)
#define WIFSIGNALED(s) 0
#define WTERMSIG(s) 0
#define WIFSTOPPED(s) 0
#define WSTOPSIG(s) 0
#define WCOREDUMP(s) 0

KITTY_POSIX_API pid_t waitpid(pid_t pid, int *status, int options);
