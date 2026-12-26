/*
 * process.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Internal interface between the parts of Silkie's Windows layer: the process
 * table and signal delivery in win32_posix.c and the pseudo consoles in
 * win32_conpty.c. Includes <windows.h>, so only the Windows layer's own files
 * include it.
 */

#pragma once

#include <sys/socket.h>
#include <signal.h>
// winuser.h declares mouse_event(), a name Silkie uses for its own
#define mouse_event kitty_win32_winuser_mouse_event
#include <windows.h>
#undef mouse_event

// Adds a process Silkie started to the table waitpid() and kill() work on.
// Takes ownership of the process handle and of the job (which may be NULL),
// whose processes kill() and killpg() of a negative pid terminate. When the
// process exits, SIGCHLD is delivered.
bool kitty_win32_register_child(pid_t pid, HANDLE process, HANDLE job);

// Delivers a signal to the handler installed with sigaction(), from any thread.
// Handlers must do no more than a signal handler may: kitty's write a record to
// a pipe.
void kitty_win32_raise_signal(const siginfo_t *info);

// Implemented by win32_conpty.c: the window size requests on a child's socket
// and the process at the root of its pseudo console.
int kitty_conpty_ioctl(int fd, unsigned long request, void *arg, bool *handled);
pid_t kitty_conpty_root_pid(int fd);
void kitty_conpty_forget(int fd);

// UTF-8 <-> UTF-16, the results are malloc()ed. NULL with errno set on failure.
wchar_t *kitty_win32_utf8_to_wide(const char *s);
char *kitty_win32_wide_to_utf8(const wchar_t *w);
// Sets errno from a GetLastError() value
void kitty_win32_set_errno(DWORD err);
// Writes the stack of a crash to stderr, see win32_posix.c
void kitty_win32_install_crash_reporter(void);
