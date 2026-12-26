// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package loop

import (
	"os"
	"unsafe"

	"golang.org/x/sys/windows"

	"github.com/kovidgoyal/kitty/tools/tty"
)

var proc_peek_named_pipe = windows.NewLazySystemDLL("kernel32.dll").NewProc("PeekNamedPipe")

// Writes to the console block until done, so there is nothing to wait for
// but whether pipe_r says to stop: it has data, or its writer closed it.
func write_waiter(pipe_r *os.File, term *tty.Term) func() (bool, error) {
	return func() (bool, error) {
		var avail uint32
		if r, _, _ := proc_peek_named_pipe.Call(pipe_r.Fd(), 0, 0, 0, uintptr(unsafe.Pointer(&avail)), 0); r == 0 {
			return false, nil // the writer closed the pipe
		}
		return avail == 0, nil
	}
}
