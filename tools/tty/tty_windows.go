// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package tty

// The terminal on Windows is the console: its input and output are separate
// handles, CONIN$ and CONOUT$, and what termios sets on POSIX are the
// console's input and output modes. With virtual terminal input and output
// enabled the console passes the terminal's escape codes through both ways,
// so the rest of kitten talks to it as to a POSIX terminal.

import (
	"errors"
	"fmt"
	"io"
	"os"
	"sync"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

// Termios is the state of the console: its input and output modes, and how
// a read waits, which VMIN and VTIME say on POSIX
type Termios struct {
	Input, Output uint32
	// Zero waits for input, otherwise a read returns nothing after this long
	ReadTimeout time.Duration
}

type Winsize struct {
	Row, Col, Xpixel, Ypixel uint16
}

type Term struct {
	os_file, out_file *os.File
	states            []Termios
	current           Termios
	input_cp          uint32
	output_cp         uint32
}

type TermiosOperation func(t *Termios)

const cp_utf8 = 65001 // the UTF-8 code page

// OnConsoleResize, when set, is called when a read finds that the console was
// resized: Windows has no SIGWINCH and reports the resize as console input
var OnConsoleResize func()
var on_console_resize_lock sync.Mutex

func SetConsoleResizeHandler(f func()) {
	on_console_resize_lock.Lock()
	defer on_console_resize_lock.Unlock()
	OnConsoleResize = f
}

func report_console_resize() {
	on_console_resize_lock.Lock()
	f := OnConsoleResize
	on_console_resize_lock.Unlock()
	if f != nil {
		f()
	}
}

func IsTerminal(fd uintptr) bool {
	var mode uint32
	return windows.GetConsoleMode(windows.Handle(fd), &mode) == nil
}

func SetReadTimeout(d time.Duration) TermiosOperation {
	return func(t *Termios) {
		if d > 0 {
			t.ReadTimeout = d
		} else {
			t.ReadTimeout = 0
		}
	}
}

var SetBlockingRead TermiosOperation = SetReadTimeout(0)

// Echo needs line input, so turning off line input turns off echo too
var SetNoCanonical TermiosOperation = func(t *Termios) {
	t.Input &^= windows.ENABLE_LINE_INPUT | windows.ENABLE_ECHO_INPUT
}

var SetRaw TermiosOperation = func(t *Termios) {
	t.Input &^= windows.ENABLE_LINE_INPUT | windows.ENABLE_ECHO_INPUT | windows.ENABLE_PROCESSED_INPUT | windows.ENABLE_MOUSE_INPUT | windows.ENABLE_QUICK_EDIT_MODE
	t.Input |= windows.ENABLE_VIRTUAL_TERMINAL_INPUT | windows.ENABLE_WINDOW_INPUT | windows.ENABLE_EXTENDED_FLAGS
	t.Output |= windows.ENABLE_PROCESSED_OUTPUT | windows.ENABLE_VIRTUAL_TERMINAL_PROCESSING | windows.DISABLE_NEWLINE_AUTO_RETURN
	t.ReadTimeout = 0
}

var SetNoEcho TermiosOperation = func(t *Termios) {
	t.Input &^= windows.ENABLE_ECHO_INPUT
}

var SetReadPassword TermiosOperation = func(t *Termios) {
	t.Input &^= windows.ENABLE_ECHO_INPUT | windows.ENABLE_LINE_INPUT
	t.Input |= windows.ENABLE_PROCESSED_INPUT | windows.ENABLE_VIRTUAL_TERMINAL_INPUT
	t.ReadTimeout = 0
}

func open_console(name string, access uint32) (*os.File, error) {
	p, err := windows.UTF16PtrFromString(name)
	if err != nil {
		return nil, err
	}
	h, err := windows.CreateFile(p, access, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE, nil, windows.OPEN_EXISTING, 0, 0)
	if err != nil {
		return nil, &os.PathError{Op: "open", Path: name, Err: err}
	}
	return os.NewFile(uintptr(h), name), nil
}

func new_term(in, out *os.File, operations ...TermiosOperation) (self *Term, err error) {
	self = &Term{os_file: in, out_file: out}
	if self.current, err = self.read_modes(); err != nil {
		self.Close()
		return nil, err
	}
	// Text is UTF-8 both ways, as on the other platforms
	self.input_cp, _ = windows.GetConsoleCP()
	self.output_cp, _ = windows.GetConsoleOutputCP()
	_ = windows.SetConsoleCP(cp_utf8)
	_ = windows.SetConsoleOutputCP(cp_utf8)
	if err = self.ApplyOperations(TCSANOW, operations...); err != nil {
		self.Close()
		return nil, err
	}
	return self, nil
}

// WrapTerm uses fd, a handle to the console's input or output, and opens the
// other side of the console
func WrapTerm(fd int, name string, operations ...TermiosOperation) (self *Term, err error) {
	if name == "" {
		name = fmt.Sprintf("<fd: %d>", fd)
	}
	f := os.NewFile(uintptr(fd), name)
	if f == nil {
		return nil, os.ErrInvalid
	}
	var info windows.ConsoleScreenBufferInfo
	if windows.GetConsoleScreenBufferInfo(windows.Handle(fd), &info) == nil {
		in, err := open_console("CONIN$", windows.GENERIC_READ|windows.GENERIC_WRITE)
		if err != nil {
			return nil, err
		}
		return new_term(in, f, operations...)
	}
	out, err := open_console("CONOUT$", windows.GENERIC_READ|windows.GENERIC_WRITE)
	if err != nil {
		return nil, err
	}
	return new_term(f, out, operations...)
}

func OpenTerm(name string, operations ...TermiosOperation) (self *Term, err error) {
	in, err := open_console(name, windows.GENERIC_READ|windows.GENERIC_WRITE)
	if err != nil {
		return nil, err
	}
	out, err := open_console("CONOUT$", windows.GENERIC_READ|windows.GENERIC_WRITE)
	if err != nil {
		in.Close()
		return nil, err
	}
	return new_term(in, out, operations...)
}

func OpenControllingTerm(operations ...TermiosOperation) (self *Term, err error) {
	return OpenTerm(Ctermid(), operations...)
}

// The console's input, as ctermid() names the terminal
func Ctermid() string { return "CONIN$" }

func (self *Term) Fd() int {
	if self.os_file == nil {
		return -1
	}
	return int(self.os_file.Fd())
}

func (self *Term) output_file() *os.File { return self.out_file }

func (self *Term) Close() error {
	if self.os_file == nil {
		return nil
	}
	if self.input_cp != 0 {
		_ = windows.SetConsoleCP(self.input_cp)
	}
	if self.output_cp != 0 {
		_ = windows.SetConsoleOutputCP(self.output_cp)
	}
	err := self.os_file.Close()
	if self.out_file != nil {
		if oerr := self.out_file.Close(); err == nil {
			err = oerr
		}
	}
	self.os_file, self.out_file = nil, nil
	return err
}

func (self *Term) read_modes() (ans Termios, err error) {
	if err = windows.GetConsoleMode(windows.Handle(self.os_file.Fd()), &ans.Input); err != nil {
		return ans, &os.PathError{Op: "GetConsoleMode", Path: self.os_file.Name(), Err: err}
	}
	if err = windows.GetConsoleMode(windows.Handle(self.out_file.Fd()), &ans.Output); err != nil {
		return ans, &os.PathError{Op: "GetConsoleMode", Path: self.out_file.Name(), Err: err}
	}
	ans.ReadTimeout = self.current.ReadTimeout
	return
}

func (self *Term) WasEchoOnOriginally() bool {
	if len(self.states) > 0 {
		return self.states[0].Input&windows.ENABLE_ECHO_INPUT != 0
	}
	return false
}

func (self *Term) Tcgetattr(ans *Termios) (err error) {
	*ans, err = self.read_modes()
	return
}

func (self *Term) Tcsetattr(when uintptr, t *Termios) error {
	if when == TCSAFLUSH {
		_ = windows.FlushConsoleInputBuffer(windows.Handle(self.os_file.Fd()))
	}
	if err := windows.SetConsoleMode(windows.Handle(self.os_file.Fd()), t.Input); err != nil {
		return &os.PathError{Op: "SetConsoleMode", Path: self.os_file.Name(), Err: err}
	}
	if err := windows.SetConsoleMode(windows.Handle(self.out_file.Fd()), t.Output); err != nil {
		return &os.PathError{Op: "SetConsoleMode", Path: self.out_file.Name(), Err: err}
	}
	self.current = *t
	return nil
}

func (self *Term) ApplyOperations(when uintptr, operations ...TermiosOperation) (err error) {
	if len(operations) == 0 {
		return
	}
	state, err := self.read_modes()
	if err != nil {
		return
	}
	new_state := state
	for _, op := range operations {
		op(&new_state)
	}
	if err = self.Tcsetattr(when, &new_state); err == nil {
		self.states = append(self.states, state)
	}
	return
}

func (self *Term) PopStateWhen(when uintptr) (err error) {
	if len(self.states) == 0 {
		return nil
	}
	idx := len(self.states) - 1
	if err = self.Tcsetattr(when, &self.states[idx]); err == nil {
		self.states = self.states[:idx]
	}
	return
}

func (self *Term) PopState() error {
	return self.PopStateWhen(TCSAFLUSH)
}

func (self *Term) RestoreWhen(when uintptr) (err error) {
	if len(self.states) == 0 {
		return nil
	}
	self.states = self.states[:1]
	return self.PopStateWhen(when)
}

func (self *Term) Restore() error {
	return self.RestoreWhen(TCSAFLUSH)
}

func (self *Term) RestoreAndClose() error {
	_ = self.Restore()
	return self.Close()
}

func (self *Term) Suspend() (resume func() error, err error) {
	state, err := self.read_modes()
	if err != nil {
		return nil, err
	}
	if len(self.states) > 0 {
		if err := self.Tcsetattr(TCSANOW, &self.states[0]); err != nil {
			return nil, err
		}
	}
	return func() error { return self.Tcsetattr(TCSANOW, &state) }, nil
}

func (self *Term) SuspendAndRun(callback func() error) error {
	resume, err := self.Suspend()
	if err != nil {
		return err
	}
	err = callback()
	if rerr := resume(); rerr != nil {
		err = rerr
	}
	return err
}

// The console's input is a queue of records, of which only key presses carry
// text. Its handle is signalled while the queue is not empty, so a read is
// done only when a key press with text is queued: a read waits for text and
// would wait while other records, such as resizes, are all there is. Those are
// taken off the queue here, and resizes reported.
const records_per_peek = 64 // any number works, this many are looked at a time

// INPUT_RECORD, with the KEY_EVENT_RECORD of its union, as wincon.h lays them out
type input_record struct {
	EventType uint16
	_         uint16
	Event     [16]byte
}

type key_event_record struct {
	KeyDown         int32
	RepeatCount     uint16
	VirtualKeyCode  uint16
	VirtualScanCode uint16
	UnicodeChar     uint16
	ControlKeyState uint32
}

const (
	key_event                = 0x0001
	window_buffer_size_event = 0x0004
)

var (
	kernel32                = windows.NewLazySystemDLL("kernel32.dll")
	proc_peek_console_input = kernel32.NewProc("PeekConsoleInputW")
	proc_read_console_input = kernel32.NewProc("ReadConsoleInputW")
)

func console_input_call(proc *windows.LazyProc, h windows.Handle, records []input_record) (uint32, error) {
	var n uint32
	r, _, err := proc.Call(uintptr(h), uintptr(unsafe.Pointer(&records[0])), uintptr(len(records)), uintptr(unsafe.Pointer(&n)))
	if r == 0 {
		return 0, err
	}
	return n, nil
}

func (self *Term) wait_for_text(timeout time.Duration) (bool, error) {
	text, _, err := self.wait_for_text_or(timeout, 0)
	return text, err
}

// WaitForTextOr waits for text to read or for ev to be signalled, reporting
// whether there is text
func (self *Term) WaitForTextOr(ev windows.Handle) (text bool, err error) {
	text, _, err = self.wait_for_text_or(0, ev)
	return
}

func (self *Term) wait_for_text_or(timeout time.Duration, extra windows.Handle) (bool, bool, error) {
	h := windows.Handle(self.os_file.Fd())
	handles := []windows.Handle{h}
	if extra != 0 {
		handles = append(handles, extra)
	}
	var deadline time.Time
	if timeout > 0 {
		deadline = time.Now().Add(timeout)
	}
	records := make([]input_record, records_per_peek)
	for {
		wait := uint32(windows.INFINITE)
		if timeout > 0 {
			remaining := time.Until(deadline)
			if remaining <= 0 {
				return false, false, nil
			}
			wait = uint32((remaining + time.Millisecond - 1) / time.Millisecond)
		}
		ev, err := windows.WaitForMultipleObjects(handles, false, wait)
		if err != nil {
			return false, false, err
		}
		if ev == uint32(windows.WAIT_TIMEOUT) {
			return false, false, nil
		}
		if ev == windows.WAIT_OBJECT_0+1 {
			return false, true, nil
		}
		n, err := console_input_call(proc_peek_console_input, h, records)
		if err != nil {
			return false, false, err
		}
		if n == 0 {
			continue
		}
		for i := uint32(0); i < n; i++ {
			if records[i].EventType == key_event {
				k := (*key_event_record)(unsafe.Pointer(&records[i].Event))
				if k.KeyDown != 0 && k.UnicodeChar != 0 {
					return true, false, nil
				}
			}
		}
		// Nothing to read in what is queued: take it off the queue
		consumed, err := console_input_call(proc_read_console_input, h, records[:n])
		if err != nil {
			return false, false, err
		}
		resized := false
		for i := uint32(0); i < consumed; i++ {
			if records[i].EventType == window_buffer_size_event {
				resized = true
			}
		}
		if resized {
			report_console_resize()
		}
	}
}

func (self *Term) ReadWithTimeout(b []byte, d time.Duration) (n int, err error) {
	ready, err := self.wait_for_text(d)
	if err != nil {
		return 0, err
	}
	if !ready {
		return 0, os.ErrDeadlineExceeded
	}
	return self.os_file.Read(b)
}

func (self *Term) Read(b []byte) (n int, err error) {
	ready, err := self.wait_for_text(self.current.ReadTimeout)
	if err != nil {
		return 0, err
	}
	if !ready {
		return 0, nil // VTIME expired: a read of nothing, as on POSIX
	}
	return self.os_file.Read(b)
}

func (self *Term) Write(b []byte) (int, error) {
	return self.out_file.Write(b)
}

func is_temporary_error(err error) bool {
	return errors.Is(err, io.ErrShortWrite)
}

// GetSize is the size of the console's window, in cells. The console does not
// know the size of its cells in pixels, so Xpixel and Ypixel are zero.
func GetSize(fd int) (*Winsize, error) {
	var info windows.ConsoleScreenBufferInfo
	if err := windows.GetConsoleScreenBufferInfo(windows.Handle(fd), &info); err != nil {
		out, oerr := open_console("CONOUT$", windows.GENERIC_READ|windows.GENERIC_WRITE)
		if oerr != nil {
			return nil, err
		}
		defer out.Close()
		if err = windows.GetConsoleScreenBufferInfo(windows.Handle(out.Fd()), &info); err != nil {
			return nil, err
		}
	}
	return &Winsize{
		Row: uint16(info.Window.Bottom - info.Window.Top + 1),
		Col: uint16(info.Window.Right - info.Window.Left + 1),
	}, nil
}

func (self *Term) GetSize() (*Winsize, error) {
	return GetSize(int(self.out_file.Fd()))
}
