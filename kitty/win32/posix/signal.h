/*
 * signal.h: part of Silkie's POSIX layer for Windows, see _kitty_posix.h
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * The CRT's signal.h plus the POSIX signals Silkie names. Their numbers are
 * Linux's, skipping the ones the CRT uses (SIGBREAK 21, SIGABRT 22). Nothing
 * delivers them asynchronously; win32_posix.c writes SIGCHLD, SIGHUP, SIGINT
 * and SIGTERM records into kitty's signal pipe, and kill() maps them onto
 * process termination.
 */

#pragma once
#include "_kitty_posix.h"
#include_next <signal.h>

#define SIGHUP 1
#define SIGQUIT 3
#define SIGTRAP 5
#define SIGBUS 7
#define SIGKILL 9
#define SIGUSR1 10
#define SIGUSR2 12
#define SIGPIPE 13
#define SIGALRM 14
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGTTIN 26
#define SIGTTOU 27
#define SIGWINCH 28
#define SIGIO 29
#define SIGXCPU 30
#define SIGRTMIN 34
#define KITTY_NSIG 64

typedef uint64_t sigset_t;
union sigval {
    int sival_int;
    void *sival_ptr;
};
typedef struct {
    int si_signo;
    int si_errno;
    int si_code;
    pid_t si_pid;
    uid_t si_uid;
    int si_status;
    void *si_addr;
    union sigval si_value;
} siginfo_t;
struct sigaction {
    void (*sa_handler)(int);
    void (*sa_sigaction)(int, siginfo_t *, void *);
    sigset_t sa_mask;
    int sa_flags;
};
#define SA_RESTART 0x10000000
#define SA_SIGINFO 4
#define SA_NOCLDSTOP 1
#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2
#define SI_USER 0
#define SI_QUEUE (-1)
#define CLD_EXITED 1

static inline int
sigemptyset(sigset_t *s) {
    *s = 0;
    return 0;
}
static inline int
sigfillset(sigset_t *s) {
    *s = ~(sigset_t)0;
    return 0;
}
static inline int
sigaddset(sigset_t *s, int sig) {
    if (sig <= 0 || sig >= KITTY_NSIG) {
        errno = EINVAL;
        return -1;
    }
    *s |= (sigset_t)1 << sig;
    return 0;
}
static inline int
sigdelset(sigset_t *s, int sig) {
    if (sig <= 0 || sig >= KITTY_NSIG) {
        errno = EINVAL;
        return -1;
    }
    *s &= ~((sigset_t)1 << sig);
    return 0;
}
static inline int
sigismember(const sigset_t *s, int sig) {
    return sig > 0 && sig < KITTY_NSIG && (*s & ((sigset_t)1 << sig)) != 0;
}
// No signal is ever delivered asynchronously to a thread, so there is nothing to
// block: masks are accepted and have no effect.
static inline int
sigprocmask(int how, const sigset_t *set, sigset_t *old) {
    (void)how;
    (void)set;
    if (old) *old = 0;
    return 0;
}
#define pthread_sigmask sigprocmask
// Records handlers for the signals the process layer synthesizes
KITTY_POSIX_API int sigaction(int sig, const struct sigaction *act, struct sigaction *old);
KITTY_POSIX_API int kill(pid_t pid, int sig);
// signal() for every signal number: the CRT's own aborts on a number it does
// not know, these go to the table sigaction() keeps
typedef void (*kitty_sighandler_t)(int);
KITTY_POSIX_API kitty_sighandler_t kitty_signal(int sig, kitty_sighandler_t handler);
#define signal kitty_signal
KITTY_POSIX_API int sigqueue(pid_t pid, int sig, const union sigval value);
KITTY_POSIX_API pid_t getsid(pid_t pid);
KITTY_POSIX_API pid_t getpgid(pid_t pid);
KITTY_POSIX_API pid_t setsid(void);
KITTY_POSIX_API pid_t tcgetpgrp(int fd);
KITTY_POSIX_API int killpg(pid_t pgrp, int sig);
