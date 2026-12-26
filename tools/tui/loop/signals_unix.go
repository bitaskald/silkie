// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build !windows

package loop

import (
	"os"
	"syscall"
	"time"

	"golang.org/x/sys/unix"
)

const (
	sig_winch = unix.SIGWINCH
	sig_tstp  = unix.SIGTSTP
)

func handled_signals() []os.Signal {
	return []os.Signal{unix.SIGINT, unix.SIGTERM, unix.SIGTSTP, unix.SIGHUP, unix.SIGWINCH, unix.SIGPIPE}
}

// The kernel sends SIGWINCH itself
func notify_of_resizes(chan<- os.Signal) (stop func()) { return func() {} }

func kill_self(sig syscall.Signal) {
	_ = unix.Kill(os.Getpid(), sig)
	// Give the signal time to be delivered
	time.Sleep(20 * time.Millisecond)
}

// Stop as the shell's job control expects, until SIGCONT
func stop_self() {
	_ = unix.Kill(os.Getpid(), unix.SIGSTOP)
	time.Sleep(20 * time.Millisecond)
}
