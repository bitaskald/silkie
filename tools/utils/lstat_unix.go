// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build !windows

package utils

import (
	"fmt"
	"os"
	"syscall"
	"time"

	"golang.org/x/sys/unix"
)

// Lstat is lstat() of path
func Lstat(path string) (*StatResult, error) {
	var s unix.Stat_t
	for {
		err := unix.Lstat(path, &s)
		if err == nil {
			break
		}
		if err != unix.EINTR {
			return nil, &os.PathError{Op: "lstat", Path: path, Err: err}
		}
	}
	return &StatResult{
		Mode: unix_mode_to_go(uint32(s.Mode)), Dev: uint64(s.Dev), Ino: uint64(s.Ino), Nlink: uint64(s.Nlink),
		Mtime: time.Unix(s.Mtim.Unix()), Atime: time.Unix(s.Atim.Unix()), Ctime: time.Unix(s.Ctim.Unix()),
	}, nil
}

func unix_mode_to_go(m uint32) os.FileMode {
	mode := os.FileMode(m & 0o777)
	switch m & unix.S_IFMT {
	case unix.S_IFDIR:
		mode |= os.ModeDir
	case unix.S_IFLNK:
		mode |= os.ModeSymlink
	case unix.S_IFBLK:
		mode |= os.ModeDevice
	case unix.S_IFCHR:
		mode |= os.ModeDevice | os.ModeCharDevice
	case unix.S_IFIFO:
		mode |= os.ModeNamedPipe
	case unix.S_IFSOCK:
		mode |= os.ModeSocket
	}
	if m&unix.S_ISUID != 0 {
		mode |= os.ModeSetuid
	}
	if m&unix.S_ISGID != 0 {
		mode |= os.ModeSetgid
	}
	if m&unix.S_ISVTX != 0 {
		mode |= os.ModeSticky
	}
	return mode
}

// FileDevIno is the device and inode of the file at path, which fi, from
// os.Stat() or os.Lstat() of path, describes
func FileDevIno(path string, fi os.FileInfo) (dev, ino uint64, err error) {
	if stat, ok := fi.Sys().(*syscall.Stat_t); ok {
		return uint64(stat.Dev), uint64(stat.Ino), nil
	}
	return 0, 0, fmt.Errorf("no device and inode in the stat result for %s", path)
}

// O_NOFOLLOW makes opening a symlink fail
const O_NOFOLLOW = unix.O_NOFOLLOW
