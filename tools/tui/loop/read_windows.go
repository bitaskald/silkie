// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package loop

import (
	"os"

	"golang.org/x/sys/windows"

	"github.com/kovidgoyal/go-parallel"
	"github.com/kovidgoyal/kitty/tools/tty"
	"github.com/kovidgoyal/kitty/tools/utils"
)

// Pipes cannot be waited for on Windows, so a goroutine reads pipe_r, which
// is written to or closed to stop reading, and signals an event that the
// reader waits for together with the console.
func read_from_tty(pipe_r *os.File, term *tty.Term, results_channel chan<- []byte, err_channel chan<- error, quit_channel <-chan byte, leftover_channel chan<- []byte) {
	defer func() {
		if r := recover(); r != nil {
			err := parallel.Format_stacktrace_on_panic(r, 1)
			err_channel <- err
		}
	}()
	stop, err := windows.CreateEvent(nil, 1, 0, nil)
	if err != nil {
		err_channel <- err
		close(results_channel)
		pipe_r.Close()
		return
	}
	go func() {
		b := []byte{0}
		_, _ = pipe_r.Read(b)
		_ = windows.SetEvent(stop)
	}()
	defer func() {
		close(results_channel)
		pipe_r.Close()
		windows.CloseHandle(stop)
	}()

	const bufsize = 2 * utils.DEFAULT_IO_BUFFER_SIZE
	buf := make([]byte, bufsize)
	for {
		if len(buf) < 64 {
			buf = make([]byte, bufsize)
		}
		text, err := term.WaitForTextOr(stop)
		if err != nil {
			err_channel <- err
			return
		}
		if !text {
			return // asked to stop
		}
		n, err := read_ignoring_temporary_errors(term, buf)
		if err != nil {
			err_channel <- err
			return
		}
		if n == 0 {
			continue
		}
		send := buf[:n]
		buf = buf[n:]
		select {
		case results_channel <- send:
		case <-quit_channel:
			leftover_channel <- send
			return
		}
	}
}
