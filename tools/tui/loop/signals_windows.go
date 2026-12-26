// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package loop

import (
	"os"
	"syscall"

	"github.com/kovidgoyal/kitty/tools/tty"
)

// Windows has neither of these signals. A resize of the console arrives as
// console input, which the tty reports and is passed on as SIGWINCH, with the
// number Linux gives it. Nothing sends SIGTSTP: consoles have no job control.
const (
	sig_winch = syscall.Signal(28)
	sig_tstp  = syscall.Signal(20)
)

// Go turns Ctrl+C and Ctrl+Break into SIGINT, and closing the console,
// logging off and shutting down into SIGTERM
func handled_signals() []os.Signal {
	return []os.Signal{syscall.SIGINT, syscall.SIGTERM}
}

func notify_of_resizes(ch chan<- os.Signal) (stop func()) {
	tty.SetConsoleResizeHandler(func() {
		select {
		case ch <- sig_winch:
		default: // a resize is already waiting to be handled
		}
	})
	return func() { tty.SetConsoleResizeHandler(nil) }
}

// Windows cannot end a process by a signal: it exits with the status a shell
// gives a program killed by one
func kill_self(sig syscall.Signal) {
	os.Exit(128 + int(sig))
}

func stop_self() {}
