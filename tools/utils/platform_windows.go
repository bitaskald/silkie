// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package utils

import (
	"errors"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"strings"
	"syscall"

	"golang.org/x/sys/windows"
)

// The modes of Access(), which Windows does not have
const (
	R_OK = 4
	W_OK = 2
	X_OK = 1
)

// The suffix of executable files
const ExeSuffix = ".exe"

// Access checks what Windows can say of the Access() modes without opening
// the file: that it exists, that it is not read only for W_OK and that, for
// X_OK, it is a directory or has an extension Windows runs.
func Access(path string, mode uint32) error {
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return err
	}
	attrs, err := windows.GetFileAttributes(p)
	if err != nil {
		return err
	}
	is_dir := attrs&windows.FILE_ATTRIBUTE_DIRECTORY != 0
	if mode&W_OK != 0 && attrs&windows.FILE_ATTRIBUTE_READONLY != 0 && !is_dir {
		return windows.ERROR_ACCESS_DENIED
	}
	if mode&X_OK != 0 && !is_dir && !IsWindowsExecutableName(path) {
		return windows.ERROR_ACCESS_DENIED
	}
	return nil
}

// IsWindowsExecutableName is whether Windows runs files with the extension of
// path, from PATHEXT
func IsWindowsExecutableName(path string) bool {
	ext := strings.ToLower(filepath.Ext(path))
	if ext == "" {
		return false
	}
	pathext := os.Getenv("PATHEXT")
	if pathext == "" {
		pathext = ".COM;.EXE;.BAT;.CMD"
	}
	for _, e := range strings.Split(strings.ToLower(pathext), ";") {
		if e == ext {
			return true
		}
	}
	return false
}

// The names a command may have on disk: as given if it has an extension
// Windows runs, else with each such extension
func exe_names(cmd string) []string {
	if IsWindowsExecutableName(cmd) {
		return []string{cmd}
	}
	pathext := os.Getenv("PATHEXT")
	if pathext == "" {
		pathext = ".COM;.EXE;.BAT;.CMD"
	}
	var ans []string
	for _, e := range strings.Split(pathext, ";") {
		if e != "" {
			ans = append(ans, cmd+strings.ToLower(e))
		}
	}
	return ans
}

func windows_local_app_data() string {
	if q := os.Getenv("LOCALAPPDATA"); q != "" {
		return q
	}
	return Expanduser("~/AppData/Local")
}

// The configuration directory, chosen as the launcher chooses it, see
// config_dir() in kitty/launcher/win32-main.c
func windows_config_dir() string {
	if q := os.Getenv("XDG_CONFIG_HOME"); q != "" {
		x := filepath.Join(Expanduser(q), "silkie")
		if s, err := os.Stat(x); err == nil && s.IsDir() {
			return Abspath(x)
		}
	}
	base := os.Getenv("APPDATA")
	if base == "" {
		base = Expanduser("~/AppData/Roaming")
	}
	ans := filepath.Join(base, "silkie")
	_ = os.MkdirAll(ans, 0o755)
	return ans
}

func macos_user_cache_dir() string { return "" }

// NameMax is the longest name of a directory entry, in bytes: 255 UTF-16
// units, each of which takes at most three bytes in UTF-8
const NameMax = 255 * 3

// NewSessionAttr starts a program in a process group of its own, the nearest
// Windows has to a session
func NewSessionAttr() *syscall.SysProcAttr {
	return &syscall.SysProcAttr{CreationFlags: windows.CREATE_NEW_PROCESS_GROUP}
}

// KillProcessGroup kills p. Windows process groups are for console control
// events and cannot be killed as one; the processes p started are not killed.
func KillProcessGroup(p *os.Process) { _ = p.Kill() }

// ProcessExists is whether the process pid exists
func ProcessExists(pid int) bool {
	h, err := windows.OpenProcess(windows.SYNCHRONIZE, false, uint32(pid))
	if err != nil {
		// A process that exists may still refuse to be opened
		return errors.Is(err, windows.ERROR_ACCESS_DENIED)
	}
	defer windows.CloseHandle(h)
	ev, err := windows.WaitForSingleObject(h, 0)
	return err == nil && ev == uint32(windows.WAIT_TIMEOUT)
}

// RaiseSignal ends this process as sig would: Windows cannot end a process
// by a signal, so it exits with the status a shell gives one killed by sig
func RaiseSignal(sig syscall.Signal) { os.Exit(128 + int(sig)) }

// ReplaceStdin makes a copy of f the standard input
func ReplaceStdin(f *os.File) error {
	var h windows.Handle
	p := windows.CurrentProcess()
	if err := windows.DuplicateHandle(p, windows.Handle(f.Fd()), p, &h, 0, true, windows.DUPLICATE_SAME_ACCESS); err != nil {
		return err
	}
	if err := windows.SetStdHandle(windows.STD_INPUT_HANDLE, h); err != nil {
		windows.CloseHandle(h)
		return err
	}
	os.Stdin = os.NewFile(uintptr(h), f.Name())
	return nil
}

// FileIdentity identifies the file f and its version: volume, file index and
// modification time
func FileIdentity(f *os.File) (string, error) {
	var info windows.ByHandleFileInformation
	if err := windows.GetFileInformationByHandle(windows.Handle(f.Fd()), &info); err != nil {
		return "", err
	}
	index := uint64(info.FileIndexHigh)<<32 | uint64(info.FileIndexLow)
	return fmt.Sprintf("%d:%d:%d", info.VolumeSerialNumber, index, info.LastWriteTime.Nanoseconds()), nil
}

// CheckPrivateFile accepts the file s describes: Windows files have no POSIX
// owner or permissions. Silkie keeps private files in folders of the user's
// profile, whose access control lists admit only the user.
func CheckPrivateFile(s fs.FileInfo) error { return nil }

// TerminateProcess ends the process pid: Windows cannot ask another process
// to exit
func TerminateProcess(pid int) {
	if h, err := windows.OpenProcess(windows.PROCESS_TERMINATE, false, uint32(pid)); err == nil {
		_ = windows.TerminateProcess(h, 128+15)
		windows.CloseHandle(h)
	}
}

// Windows file systems have no named pipes
func Mkfifo(path string, mode uint32) error {
	return &os.PathError{Op: "mkfifo", Path: path, Err: errors.ErrUnsupported}
}

// StopSelf does nothing: consoles have no job control
func StopSelf() {}

// Exec runs the program at argv0 in place of this one, as nearly as Windows
// allows, which cannot replace a process: the program runs with this
// process's console and standard handles, and this process exits with its
// exit status when it ends. Ctrl+C reaches both, so this one ignores it.
func Exec(argv0 string, argv []string, envv []string) error {
	cmd := exec.Command(argv0)
	cmd.Args = argv
	cmd.Env = envv
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	signal.Ignore(os.Interrupt)
	if err := cmd.Start(); err != nil {
		signal.Reset(os.Interrupt)
		return err
	}
	err := cmd.Wait()
	var ee *exec.ExitError
	if err == nil || errors.As(err, &ee) {
		os.Exit(cmd.ProcessState.ExitCode())
	}
	return err
}

// Callers read the file instead
func mmap_readonly(f *os.File, size int) ([]byte, error) { return nil, errors.ErrUnsupported }
func munmap_readonly(b []byte) error                     { return nil }
