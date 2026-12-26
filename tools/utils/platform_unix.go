//go:build !windows

package utils

import (
	"errors"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"time"

	"golang.org/x/sys/unix"
)

const (
	R_OK = unix.R_OK
	W_OK = unix.W_OK
	X_OK = unix.X_OK
)

// The suffix of executable files
const ExeSuffix = ""

func Access(path string, mode uint32) error {
	return unix.Access(path, mode)
}

func mmap_readonly(f *os.File, size int) ([]byte, error) {
	return unix.Mmap(int(f.Fd()), 0, size, unix.PROT_READ, unix.MAP_PRIVATE)
}

func munmap_readonly(b []byte) error { return unix.Munmap(b) }

// NameMax is the longest name of a directory entry, in bytes
const NameMax = unix.NAME_MAX

// NewSessionAttr starts a program in a session of its own, so that it and
// everything it starts can be killed together with KillProcessGroup()
func NewSessionAttr() *syscall.SysProcAttr { return &syscall.SysProcAttr{Setsid: true} }

// KillProcessGroup kills the group p leads
func KillProcessGroup(p *os.Process) { _ = unix.Kill(-p.Pid, unix.SIGKILL) }

// ProcessExists is whether the process pid exists
func ProcessExists(pid int) bool {
	err := unix.Kill(pid, 0)
	return err == nil || errors.Is(err, unix.EPERM)
}

// RaiseSignal sends sig to this process
func RaiseSignal(sig syscall.Signal) { _ = unix.Kill(os.Getpid(), sig) }

// ReplaceStdin makes f the standard input, which f's descriptor is copied to
func ReplaceStdin(f *os.File) error { return unix.Dup2(int(f.Fd()), int(os.Stdin.Fd())) }

// FileIdentity identifies the file f and its version: device, inode and
// modification time
func FileIdentity(f *os.File) (string, error) {
	var s unix.Stat_t
	if err := unix.Fstat(int(f.Fd()), &s); err != nil {
		return "", err
	}
	return fmt.Sprintf("%d:%d:%d", s.Dev, s.Ino, s.Mtim.Nano()), nil
}

// CheckPrivateFile checks that the file s describes belongs to this user and
// group, and that only its owner can read and write it
func CheckPrivateFile(s fs.FileInfo) error {
	if stat, ok := s.Sys().(syscall.Stat_t); ok {
		if os.Getuid() != int(stat.Uid) || os.Getgid() != int(stat.Gid) {
			return fmt.Errorf("Incorrect owner on file %s", s.Name())
		}
	}
	if s.Mode().Perm() != 0o600 {
		return fmt.Errorf("Incorrect permissions on file %s", s.Name())
	}
	return nil
}

// TerminateProcess asks the process pid to exit, with SIGTERM
func TerminateProcess(pid int) { _ = unix.Kill(pid, unix.SIGTERM) }

// Mkfifo makes a named pipe at path
func Mkfifo(path string, mode uint32) error { return unix.Mkfifo(path, mode) }

// StopSelf stops the process as Ctrl+Z does, until SIGCONT
func StopSelf() {
	_ = unix.Kill(os.Getpid(), unix.SIGSTOP)
	time.Sleep(20 * time.Millisecond)
}

// Exec replaces the process with the program at argv0
func Exec(argv0 string, argv []string, envv []string) error {
	return unix.Exec(argv0, argv, envv)
}

// The names a command may have on disk
func exe_names(cmd string) []string { return []string{cmd} }

func windows_config_dir() string     { return "" }
func windows_local_app_data() string { return "" }

func macos_user_cache_dir() string {
	// Sadly Go does not provide confstr() so we use this hack.
	// Note that given a user generateduid and uid we can derive this by using
	// the algorithm at https://github.com/ydkhatri/MacForensics/blob/master/darwin_path_generator.py
	// but I cant find a good way to get the generateduid. Requires calling dscl in which case we might as well call getconf
	// The data is in /var/db/dslocal/nodes/Default/users/<username>.plist but it needs root
	// So instead we use various hacks to get it quickly, falling back to running /usr/bin/getconf

	is_ok := func(m string) bool {
		s, err := os.Stat(m)
		if err != nil {
			return false
		}
		stat, ok := s.Sys().(syscall.Stat_t)
		return ok && s.IsDir() && int(stat.Uid) == os.Geteuid() && s.Mode().Perm() == 0o700 && Access(m, X_OK|W_OK|R_OK) == nil
	}

	if tdir := strings.TrimRight(os.Getenv("TMPDIR"), "/"); filepath.Base(tdir) == "T" {
		if m := filepath.Join(filepath.Dir(tdir), "C"); is_ok(m) {
			return m
		}
	}

	matches, err := filepath.Glob("/private/var/folders/*/*/C")
	if err == nil {
		for _, m := range matches {
			if is_ok(m) {
				return m
			}
		}
	}
	out, err := exec.Command("/usr/bin/getconf", "DARWIN_USER_CACHE_DIR").Output()
	if err == nil {
		return strings.TrimRight(strings.TrimSpace(UnsafeBytesToString(out)), "/")
	}
	return ""
}
