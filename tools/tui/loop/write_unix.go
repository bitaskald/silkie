// License: GPLv3 Copyright: 2022, Kovid Goyal, <kovid at kovidgoyal.net>

//go:build !windows

package loop

import (
	"os"
	"syscall"

	"github.com/kovidgoyal/kitty/tools/tty"
	"github.com/kovidgoyal/kitty/tools/utils"
)

// write_waiter returns a function that waits until the terminal can be
// written to, returning false when pipe_r says to stop writing
func write_waiter(pipe_r *os.File, term *tty.Term) func() (bool, error) {
	selector := utils.CreateSelect(2)
	pipe_fd := int(pipe_r.Fd())
	tty_fd := term.Fd()
	selector.RegisterRead(pipe_fd)
	selector.RegisterWrite(tty_fd)
	return func() (bool, error) {
		for {
			n, err := selector.WaitForever()
			if err != nil && err != syscall.EINTR {
				return false, err
			}
			if n > 0 {
				break
			}
		}
		return !selector.IsReadyToRead(pipe_fd), nil
	}
}
